// bridge.cpp — the ESP ROM loader USB bridge (SPEC §14, D6).
//
// Trigger frames: the SPEC names the ROM loader SYNC as 0x55 0x57
// followed by the sync request pattern; esptool's on-wire sync is also
// the SLIP frame C0 00 08 04 00 07 07 12 20 55... C0. Both shapes are
// matched (the shared 07 07 12 20 sync-data signature makes a false
// trigger from log traffic impossible).
#include "bridge.h"

#include <Arduino.h>
#include <Adafruit_SleepyDog.h>
#include <string.h>

#include "linkdev.h"
#include "ilog.h"

namespace tlm {

namespace {

constexpr uint32_t kNoAnswerTimeoutMs = 10000;   // §14: 10 s pre-answer
constexpr uint32_t kSilentTimeoutMs = 30000;     // §14: 30 s silence

// SLIP frame marker + the ROM loader command IDs we track
constexpr uint8_t kSlipEnd = 0xC0;
constexpr uint8_t kCmdChangeBaud = 0x0F;

// ---- trigger ----------------------------------------------------------------
// esptool and WebSerial ESPTool open with the ROM loader's SYNC command,
// SLIP-framed: C0 | 00 08 24 00 | 00 00 00 00 | 07 07 12 20 55 x 32 | C0,
// and repeat it while connecting. Byte-exact sequential match (the
// tronbyt-matrixportal-m4 pattern, port proven on this board); 0xC0 is
// invalid UTF-8 and 0x00 cannot be typed, so console text never matches.
static const uint8_t kEspSync[] = {0xC0, 0x00, 0x08, 0x24, 0x00, 0x00, 0x00,
                                   0x00, 0x00, 0x07, 0x07, 0x12, 0x20};

constexpr int kMaxWin = 16;

uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

}  // namespace

// ---- SLIP frame tracking over both directions ----------------------------
// ROM loader frames: C0 dir cmd size_lo size_hi data... C0. We need
// dir+cmd, and for a host CHANGE_BAUDRATE request the 4-byte data word
// (the new baud). Escape sequences (0xDB 0xDC) are not tracked: the
// dir/cmd/size and baud bytes are never escaped on the wire. (The Slip
// state struct lives in bridge.h.)

static void slip_feed(Bridge::Slip& s, uint8_t b, bool from_host,
                      bool* change_baud_seen, bool* frame_closed,
                      uint32_t* baud_out) {
    if (!s.in_frame) {
        if (b == kSlipEnd) {
            s.in_frame = true;
            s.idx = 0;
            s.dir = 0;
            s.cmd = 0;
            s.data_word = 0;
        }
        return;
    }
    if (b == kSlipEnd) {
        if (from_host && s.cmd == kCmdChangeBaud && s.idx >= 8) {
            *change_baud_seen = true;
            if (baud_out) *baud_out = le32((const uint8_t*)&s.data_word);
        }
        if (!from_host && s.idx >= 2) *frame_closed = true;
        s.reset();
        return;
    }
    if (s.idx == 0) s.dir = b;
    else if (s.idx == 1) s.cmd = b;
    else if (from_host && s.cmd == kCmdChangeBaud && s.idx >= 4 &&
             s.idx <= 7) {
        s.data_word |= ((uint32_t)b) << ((s.idx - 4) * 8);
    }
    s.idx++;
    if (s.idx > 200) s.reset();  // runaway frame: resync
}

// ---- Bridge ----------------------------------------------------------------

bool Bridge::check_trigger() {
    if (active_) return true;
    uint8_t buf[64];
    int n;
    while ((n = io_.cdc_read(buf, (int)sizeof(buf))) > 0) {
        for (int i = 0; i < n; ++i) {
            if ((uint8_t)buf[i] == kEspSync[sync_matched_]) {
                if (++sync_matched_ == (int)sizeof(kEspSync)) {
                    sync_matched_ = 0;
                    return true;
                }
            } else {
                sync_matched_ =
                    ((uint8_t)buf[i] == kEspSync[0]) ? 1 : 0;
            }
        }
    }
    return false;
}

void Bridge::enter(void (*enter_hw)(void*), void* ctx) {
    if (enter_hw) enter_hw(ctx);  // CS high + SPI.end, GPIO0 LOW + EN pulse
    active_ = true;
    host_slip_.reset();
    esp_slip_.reset();
    sync_matched_ = 0;
    baud_pending_ = false;
    baud_new_ = 0;
}

bool Bridge::task(uint32_t) {
    if (!active_) return false;

    // The tronbyt-matrixportal-m4 runBridge() loop, ported in behavior:
    // forward both directions, follow the host baud, leave on the
    // proven idle rules, end by resetting both chips. Never returns.
    bool esp_answered = false;
    bool closed_ = false;
    uint32_t last_traffic = millis();
    uint8_t buf[256];
    for (;;) {
        Watchdog.reset();
        uint32_t now = millis();

        // host -> ESP (CHANGE_BAUDRATE frames tracked while forwarding)
        int n = io_.cdc_read(buf, (int)sizeof(buf));
        if (n > 0) {
            for (int i = 0; i < n; ++i) slip_feed_host(buf[i]);
            Serial2.write(buf, n);
            last_traffic = now;
        }

        // ESP -> host
        n = 0;
        while (n < (int)sizeof(buf) && Serial2.available() > 0) {
            int c = Serial2.read();
            if (c < 0) break;
            buf[n++] = (uint8_t)c;
        }
        if (n > 0) {
            for (int i = 0; i < n; ++i)
                slip_feed(esp_slip_, buf[i], false, nullptr, &closed_, nullptr);
            if (closed_ && baud_pending_) {
                // the change-baud ack just went by at the old baud:
                // follow it now (esptool switches right after)
                apply_baud(baud_new_);
                baud_pending_ = false;
            }
            closed_ = false;
            io_.cdc_write(buf, n);
            if (!esp_answered && memchr(buf, 0xC0, (size_t)n)) esp_answered = true;
            last_traffic = now;
        }

        // the proven exits; the port-closed case falls out of the idle
        // rules (cdc_read gates on dtr, so a closed port stops traffic)
        const char* why = nullptr;
        uint32_t idle = now - last_traffic;
        if (!esp_answered && idle >= kNoAnswerTimeoutMs)
            why = "no answer from the ESP32 loader";
        else if (idle >= kSilentTimeoutMs)
            why = "idle";
        if (why) {
            // Leave CLEANLY (the NVIC_SystemReset exit wedged the pair
            // after every flash — paid 3x on hardware 2026-12-21): boot
            // the ESP's app, re-arm Serial2 (a mid-session end() from
            // baud-following may have left the SERCOM odd) and the SPI
            // link, and hand control back to the app, which re-runs
            // HELLO on the next pass.
            pinMode(kPinEspGpio0, OUTPUT);
            digitalWrite(kPinEspGpio0, HIGH);
            digitalWrite(kPinEspEn, LOW);
            delay(20);
            digitalWrite(kPinEspEn, HIGH);
            delay(50);                       // let the app boot start
            Watchdog.reset();
            pinMode(kPinEspGpio0, INPUT);    // strap only sampled at reset
            Serial2.end();
            Serial2.begin(115200);
            m2::Log.printf("bridge mode ended (%s); resuming\n", why);
            active_ = false;
            return false;
        }
    }
}

void Bridge::slip_feed_host(uint8_t b) {
    bool cb = false;
    uint32_t baud = 0;
    slip_feed(host_slip_, b, true, &cb, nullptr, &baud);
    if (cb) {
        // esptool syncs at 115200 then asks the loader to switch; the
        // ESP answers at the OLD baud first, so the switch is applied
        // when that response frame closes (forward_esp_to_host)
        baud_pending_ = true;
        baud_new_ = baud;
    }
}

void Bridge::apply_baud(uint32_t baud) {
    if (baud < 9600 || baud > 2000000) return;
    Serial2.end();
    Serial2.begin((unsigned long)baud);
}

}  // namespace tlm
