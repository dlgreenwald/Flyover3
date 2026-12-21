// link_task.cpp — the core-1 SPI slave (see link_task.h).
//
// IRAM note (SPEC §12): arduino-esp32 ships prebuilt IDF libs with
// CONFIG_SPI_SLAVE_ISR_IN_IRAM already enabled (the IDF Kconfig
// default), so the driver's own slave ISR runs from IRAM. Our
// post_setup_cb is IRAM_ATTR on top. If a future core drops that
// config, the only backstop is the M4's 50 ms READY timeout — keep the
// ISR clean either way (no flash access here; NVS work is delegated).
#include "link_task.h"

#include <cstring>

#include "Arduino.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "soc/gpio_struct.h"
#include "driver/spi_slave.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "core/cfg.h"
#include "fetcher.h"
#include "image_info.h"
#include "log_ring.h"
#include "snapshot.h"
#include "status.h"

namespace dev {

using namespace m3;


// ---- wiring (SPEC §2, fixed) ------------------------------------------------
static constexpr gpio_num_t PIN_SCK = GPIO_NUM_18;
static constexpr gpio_num_t PIN_MOSI = GPIO_NUM_14;   // master-out, our input
static constexpr gpio_num_t PIN_MISO = GPIO_NUM_23;   // master-in, our output
static constexpr int PIN_CS = 5;
static constexpr int PIN_READY = 33;

// post_setup_cb: transaction setup done, buffers loaded — the master
// may clock. IRAM_ATTR + register write only.
static void IRAM_ATTR post_setup_cb(spi_slave_transaction_t*) {
    GPIO.out1_w1ts.val = (1UL << (PIN_READY - 32));
}

namespace {

inline void ready_set(bool high) {
    if (high)
        GPIO.out1_w1ts.val = (1UL << (PIN_READY - 32));
    else
        GPIO.out1_w1tc.val = (1UL << (PIN_READY - 32));
}

// ---- dispatcher table (SPEC §9): one row per request type -------------------

struct ReqDesc {
    uint8_t type;
    uint16_t min_proto_minor;
    uint32_t requires_caps;   // the caps this feature ADVERTISES (the
                              // ESP is the responder; the M4 gates on
                              // what it knows we have)
    uint16_t len_min;         // length bounds; trailing unknown bytes
                              // are ignored (SPEC §8)
    uint16_t len_max;
};

constexpr ReqDesc kDispatch[] = {
    {TL_T_NOP, 0, 0, 0, TL_MAX_PAYLOAD},
    {TL_T_STATUS, 0, 0, 24, TL_MAX_PAYLOAD},
    {TL_T_SETUP, 0, 0, 0, TL_MAX_PAYLOAD},       // reserved: always refused
    {TL_T_CFG_SET, 0, 0, sizeof(tl_cfg), TL_MAX_PAYLOAD},
    {TL_T_TRACK_GET, 0, 0, 0, 0},
    {TL_T_TRACK_REFRESH, 0, TL_CAP_TRACK_REFRESH, 0, 0},
    {TL_T_LOG_GET, 0, TL_CAP_LOG, 4, TL_MAX_PAYLOAD},
    {TL_T_HELLO, 0, 0, 0, 0},
};

const ReqDesc* find_desc(uint8_t type) {
    for (const ReqDesc& d : kDispatch)
        if (d.type == type) return &d;
    return nullptr;
}

// ---- response staging -------------------------------------------------------

uint8_t rx_buf[TL_FRAME_SIZE] __attribute__((aligned(4)));
uint8_t tx_buf[TL_FRAME_SIZE] __attribute__((aligned(4)));
uint16_t last_served_log_seq = 0;   // STATUS.log_pending cursor

void encode_resp(uint8_t type, uint8_t status, uint16_t seq,
                 const void* payload, uint16_t len) {
    tl_frame_encode(tx_buf, sizeof(tx_buf), type, status, seq, payload, len);
}

// The framing-garbage answer (SPEC §5): header unreadable.
void encode_garbage_resp() {
    encode_resp(0xFF, TL_S_ERR_FRAMING, 0xFFFF, nullptr, 0);
}

// ---- per-type handlers ------------------------------------------------------

void fill_hello(tl_hello_resp* h) {
    const ImageInfo& info = image_info();
    *h = tl_hello_resp{};
    h->proto_major = info.proto_major;
    h->proto_minor = info.proto_minor;
    h->caps = info.caps;
    strncpy(h->fw_semver, info.fw_semver, sizeof(h->fw_semver) - 1);
    h->build_id = info.build_id;
    h->image_sha_prefix = info.image_sha_prefix;
    h->compile_epoch = info.compile_epoch;
    h->image_size = info.image_size;
    h->hw_rev = info.hw_rev;
}

void fill_status(tl_status_resp* s) {
    Telemetry t = status_read();
    const ImageInfo& info = image_info();
    *s = tl_status_resp{};
    s->wifi_state = t.wifi_state;
    s->rssi = t.rssi;
    s->track_state = t.track_state;
    s->last_http_code = t.http_code;
    s->cfg_crc = t.cfg_crc;
    s->uptime_s = (uint32_t)(millis() / 1000);
    s->heap_free = t.heap_free;
    s->fetch_ok = t.fetch_ok;
    s->fetch_fail = t.fetch_fail;
    s->quota_rem = t.quota_rem;
    double now = (double)millis() / 1000.0;
    // saturate, not truncate: a quota park (remaining <= 2) can wait
    // >65535 s, and a wrapped value would corrupt the M4's bar timing
    // and its cycle detection
    double pn = t.next_fetch_mono > now ? (t.next_fetch_mono - now) : 0.0;
    s->poll_next_s = (uint16_t)(pn > 65535.0 ? 65535.0 : pn);
    // LOG_LINK off => advertise nothing pending (the M4 will not pull)
    if (fetcher_log_link())
        s->log_pending = (uint16_t)log_ring().pending(last_served_log_seq);
    uint16_t dropped = 0, next_seq = 0;
    log_ring().counters(&next_seq, &dropped);
    s->log_dropped = dropped;
    s->log_next_seq = next_seq;
    s->proto_major = info.proto_major;
    s->proto_minor = info.proto_minor;
    s->build_id = info.build_id;
    s->ip = t.ip;
    strncpy(s->fw_semver, info.fw_semver, sizeof(s->fw_semver) - 1);
}

// TRACK_GET: copy the snapshot out (never blocks, never triggers
// network work) and patch the live telemetry fields so a long-dwelling
// display record still shows a counting-down clock.
void fill_track(tl_track_data* d) {
    snapshot().read(d);
    Telemetry t = status_read();
    double now = (double)millis() / 1000.0;
    d->poll_next_s = (uint16_t)(t.next_fetch_mono > now
                                    ? (t.next_fetch_mono - now)
                                    : 0.0);
    d->quota_rem = t.quota_rem;
    d->http_code = t.http_code;
    d->rssi = t.rssi;
    if (t.last_fetch_mono >= 0) {
        double age = now - t.last_fetch_mono;
        if (age < 0) age = 0;
        if (age > 65535) age = 65535;
        d->fetch_age_s = (uint16_t)age;
    }
}

// TRACK_REFRESH policy (SPEC §7/§12 — documented decline rules):
//   - a fetch already in flight: ERR_NOT_READY (the refresh would race
//     the same cycle)
//   - the pacer floor has not elapsed since the last fetch: the wire
//     is free, the QUOTA is not — decline with ERR_NOT_READY (the M4's
//     DOWN button then shows the unchanged countdown)
//   - AUTH parked (suspended key): ERR_NOT_READY — never hammer a
//     suspended key; it extends the suspension
//   - otherwise accepted: the fetcher runs one cycle at its next
//     opportunity (unparked, that is immediate)
uint8_t try_track_refresh() {
    Telemetry t = status_read();
    double now = (double)millis() / 1000.0;
    if (t.fetch_in_flight) return TL_S_ERR_NOT_READY;
    double floor_s = fetcher_min_interval_s();
    if (t.last_fetch_mono >= 0 && now - t.last_fetch_mono < floor_s)
        return TL_S_ERR_NOT_READY;
    if (t.track_state == TL_ST_AUTH) return TL_S_ERR_NOT_READY;
    fetcher_request_refresh();
    return TL_S_OK;
}

void fill_log_data(const uint8_t* req, uint16_t req_len, uint8_t* out,
                   uint16_t* out_len, uint8_t* status) {
    tl_log_req r{};
    if (req_len >= sizeof(r)) memcpy(&r, req, sizeof(r));
    uint8_t maxr = r.max_records ? r.max_records : 8;
    if (maxr > 21) maxr = 21;   // payload capacity: 4116 / 193 B
    tl_log_rec recs[21];
    uint16_t next_seq = 0, dropped = 0;
    bool more = false;
    int n = log_ring().query(r.since_seq, r.level_min, maxr, recs, 21,
                             &next_seq, &dropped, &more);
    last_served_log_seq = r.since_seq;
    tl_log_hdr hdr{};
    hdr.next_seq = next_seq;
    hdr.dropped_total = dropped;
    hdr.count = (uint8_t)n;
    hdr.flags = more ? 0x01 : 0x00;
    size_t off = sizeof(hdr);
    memcpy(out, &hdr, sizeof(hdr));
    for (int i = 0; i < n && off + sizeof(tl_log_rec) <= TL_MAX_PAYLOAD;
         ++i) {
        memcpy(out + off, &recs[i], sizeof(tl_log_rec));
        off += sizeof(tl_log_rec);
    }
    *out_len = (uint16_t)off;
    *status = TL_S_OK;
}

// ---- request processing -----------------------------------------------------

void process_request() {
    tl_hdr hdr;
    const uint8_t* payload;
    uint16_t plen;
    int rc = tl_frame_decode(rx_buf, sizeof(rx_buf), &hdr, &payload, &plen);
    if (rc != 0) {
        if (rc == TL_S_ERR_CRC) {
            // header readable: answer with the echoed seq
            encode_resp(TL_R(hdr.type), TL_S_ERR_CRC, hdr.seq, nullptr, 0);
        } else {
            encode_garbage_resp();
        }
        return;
    }

    if (hdr.type == TL_T_SETUP) {
        // reserved, not built this pass
        encode_resp(TL_R(hdr.type), TL_S_ERR_UNSUPPORTED, hdr.seq, nullptr,
                    0);
        return;
    }
    const ReqDesc* d = find_desc(hdr.type);
    if (!d) {
        encode_resp(TL_R(hdr.type), TL_S_ERR_TYPE, hdr.seq, nullptr, 0);
        return;
    }
    if (plen < d->len_min || plen > d->len_max) {
        encode_resp(TL_R(hdr.type), TL_S_ERR_LEN, hdr.seq, nullptr, 0);
        return;
    }

    switch (hdr.type) {
        case TL_T_NOP:
            encode_resp(TL_R(hdr.type), TL_S_OK, hdr.seq, nullptr, 0);
            return;
        case TL_T_HELLO: {
            tl_hello_resp h;
            fill_hello(&h);
            encode_resp(TL_R(hdr.type), TL_S_OK, hdr.seq, &h, sizeof(h));
            return;
        }
        case TL_T_STATUS: {
            tl_status_resp s;
            fill_status(&s);
            encode_resp(TL_R(hdr.type), TL_S_OK, hdr.seq, &s, sizeof(s));
            return;
        }
        case TL_T_TRACK_GET: {
            tl_track_data tr;
            fill_track(&tr);
            encode_resp(TL_R(hdr.type), TL_S_OK, hdr.seq, &tr, sizeof(tr));
            return;
        }
        case TL_T_TRACK_REFRESH: {
            uint8_t st = try_track_refresh();
            encode_resp(TL_R(hdr.type), st, hdr.seq, nullptr, 0);
            return;
        }
        case TL_T_CFG_SET: {
            tl_cfg in;
            memcpy(&in, payload, sizeof(in));
            tl_cfg norm;
            uint8_t ack_flags = 0;
            int vr = cfg_validate(&in, &norm, &ack_flags);
            if (vr < 0) {
                encode_resp(TL_R(hdr.type), TL_S_ERR_CFG_VER, hdr.seq,
                            nullptr, 0);
                return;
            }
            CfgReq req;
            req.cfg = norm;
            req.crc = cfg_crc_of(&in);
            req.ack_flags = ack_flags;
            if (!fetcher_submit_cfg(req)) {
                encode_resp(TL_R(hdr.type), TL_S_ERR_NOT_READY, hdr.seq,
                            nullptr, 0);
                return;
            }
            uint8_t st = TL_S_ERR_NOT_READY;
            fetcher_wait_cfg(req.crc, &st, 100);   // bounded; never blocks long
            tl_cfg_ack ack{};
            ack.applied_crc = req.crc;    // the M4's own view of the cfg
            ack.flags = ack_flags;        // bit0 adjusted
            encode_resp(TL_R(hdr.type), st, hdr.seq, &ack, sizeof(ack));
            return;
        }
        case TL_T_LOG_GET: {
            static uint8_t out[TL_MAX_PAYLOAD];
            uint16_t out_len = 0;
            uint8_t st = TL_S_OK;
            fill_log_data(payload, plen, out, &out_len, &st);
            encode_resp(TL_R(hdr.type), st, hdr.seq, out, out_len);
            return;
        }
        default:
            encode_resp(TL_R(hdr.type), TL_S_ERR_TYPE, hdr.seq, nullptr, 0);
            return;
    }
}

}  // namespace

// ---- task -------------------------------------------------------------------

void link_task_fn(void*) {
    // READY idles low (the M4's pulldown reads a dead ESP as not-ready)
    gpio_config_t io{};
    io.pin_bit_mask = (1ULL << PIN_READY);
    io.mode = GPIO_MODE_OUTPUT;
    gpio_config(&io);
    ready_set(false);

    spi_bus_config_t bus{};
    bus.mosi_io_num = PIN_MOSI;
    bus.miso_io_num = PIN_MISO;
    bus.sclk_io_num = PIN_SCK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    // Without this, IDF caps the bus at 4094 B and every 4128-B
    // transaction dies with "txdata transfer > host maximum" (the
    // tronbyt link_slave sets the same field).
    bus.max_transfer_sz = sizeof(tx_buf);

    spi_slave_interface_config_t slvc{};
    slvc.spics_io_num = PIN_CS;
    slvc.flags = 0;
    slvc.queue_size = 3;
    slvc.mode = 0;
    slvc.post_setup_cb = post_setup_cb;

    ESP_ERROR_CHECK(spi_slave_initialize(SPI2_HOST, &bus, &slvc,
                                         SPI_DMA_CH_AUTO));

    // first preload: the framing-garbage answer (discarded by the M4)
    encode_garbage_resp();
    spi_slave_transaction_t t{};
    t.length = sizeof(tx_buf) * 8;
    t.tx_buffer = tx_buf;
    t.rx_buffer = rx_buf;
    spi_slave_queue_trans(SPI2_HOST, &t, portMAX_DELAY);
    // the response is preloaded before CS falls: ready up. The M4's
    // wait-READY-high -> transfer -> wait-READY-low protocol needs the
    // line high BEFORE it asserts CS; post_setup_cb keeps it asserted
    // through setup (idempotent).
    ready_set(true);

    for (;;) {
        spi_slave_transaction_t* ret = nullptr;
        esp_err_t e = spi_slave_get_trans_result(SPI2_HOST, &ret,
                                                 pdMS_TO_TICKS(10000));
        if (e != ESP_OK) continue;   // idle; the queued txn stays armed
        // the master consumed RESP(n-1): ready means "loaded", so down
        ready_set(false);
        process_request();
        t.length = sizeof(tx_buf) * 8;
        t.tx_buffer = tx_buf;
        t.rx_buffer = rx_buf;
        spi_slave_queue_trans(SPI2_HOST, &t, portMAX_DELAY);
        ready_set(true);
    }
}

void link_task_start() {
    xTaskCreatePinnedToCore(link_task_fn, "link", 8192, nullptr, 23,
                            nullptr, 1);
}

}  // namespace dev
