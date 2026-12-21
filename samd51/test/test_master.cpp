// test/test_master.cpp — the TlMaster orchestration driven through a
// fake link: scheduling priorities (HELLO/CFG/STATUS/LOG/TRACK), the
// trailing-response seq match (§4), gate refusals, the CFG convergence
// and the ladder inputs.
//
// The fake link honors the protocol's one-transaction skew: the frame
// returned during pass N answers the request of pass N-1, echoed with
// ITS seq. Each pass below names its trailing answer explicitly.
#include "test_util.h"

#include <string.h>

#include "tb_link/link.h"
#include "core/cfg_map.h"
#include "core/link_master.h"

using namespace tlm;
using namespace m2;

static uint8_t g_tx[TL_FRAME_SIZE];
static int g_log_recs = 0, g_log_gaps = 0, g_banners = 0, g_refresh_acks = 0;
static void h_log(void*, uint16_t, uint32_t, uint8_t, const char*, uint8_t,
                  const char*, uint8_t) {
    ++g_log_recs;
}
static void h_gap(void*, uint16_t, uint16_t, uint16_t) { ++g_log_gaps; }
static void h_banner(void*, const tl_hello_resp&) { ++g_banners; }
static void h_refresh(void*, uint8_t) { ++g_refresh_acks; }

static tl_hello_resp make_hello() {
    tl_hello_resp h;
    memset(&h, 0, sizeof(h));
    h.proto_major = TL_PROTO_MAJOR;
    h.proto_minor = TL_PROTO_MINOR;
    h.caps = TL_CAP_QUOTA | TL_CAP_TRACK_REFRESH | TL_CAP_LOG |
             TL_CAP_CARRIER;
    strcpy(h.fw_semver, "0.1.0");
    h.build_id = 2026122000u;
    return h;
}

// encode an ESP answer: type = R(producing req), seq = its seq
static void enc(uint8_t req_type, uint16_t seq, const void* payload,
                uint16_t len, uint8_t status = TL_S_OK) {
    tl_frame_encode(g_tx, sizeof(g_tx), TL_R(req_type), status, seq,
                    payload, len);
}

int main() {
    MasterHooks hooks{h_log, h_gap, h_refresh, h_banner, nullptr};
    TlMaster m(hooks);
    tl_hello_resp hh = make_hello();
    Req r;

    // ---- boot: HELLO immediately; its answer trails into pass 2 ----
    m.step(0, &r);
    CHECK(r.type == TL_T_HELLO && r.seq == 1 && !r.skip);
    m.on_xfer(0, false, nullptr);   // pass 1: nothing preloaded yet
    CHECK(m.stats().xfer_fails == 1);
    CHECK(m.ladder().failed_polls() == 1);

    m.step(10, &r);                 // filler NOP carries the HELLO_RESP
    CHECK(r.type == TL_T_NOP && r.seq == 2);
    enc(TL_T_HELLO, 1, &hh, sizeof(hh));
    m.on_xfer(10, true, g_tx);
    CHECK(m.gate() == TL_LINK_OK);
    CHECK(g_banners == 1);
    CHECK(m.cfg_dirty());           // always CFG_SET after a HELLO (§8.3)

    // ---- CFG_SET next (immediate: never sent before) ----
    Settings s;
    tl_cfg c;
    build_cfg(s, &c);
    m.set_cfg(c);
    m.step(20, &r);
    CHECK(r.type == TL_T_CFG_SET && r.seq == 3 && r.len == sizeof(tl_cfg));
    CHECK(memcmp(r.payload, &c, sizeof(c)) == 0);
    tl_cfg_ack ack;
    memset(&ack, 0, sizeof(ack));
    ack.applied_crc = tlm::cfg_crc(c);
    m.step(30, &r);                 // filler; CFG ack trails right here
    CHECK(r.type == TL_T_NOP);
    enc(TL_T_CFG_SET, 3, &ack, sizeof(ack));
    m.on_xfer(30, true, g_tx);
    CHECK(!m.cfg_dirty());

    // ---- STATUS lands its telemetry; log_pending=5 pulls LOG_GET ----
    tl_status_resp st;
    memset(&st, 0, sizeof(st));
    st.proto_major = TL_PROTO_MAJOR;
    st.proto_minor = TL_PROTO_MINOR;
    st.build_id = hh.build_id;
    st.cfg_crc = tlm::cfg_crc(c);
    st.uptime_s = 100;
    st.log_pending = 5;
    st.quota_rem = 412;
    st.wifi_state = 2;
    m.step(260, &r);
    CHECK(r.type == TL_T_STATUS && r.seq == 5);
    enc(TL_T_NOP, 4, nullptr, 0);           // the pass-30 NOP: OK
    m.on_xfer(260, true, g_tx);
    m.step(270, &r);                        // filler; the STATUS home
    CHECK(r.type == TL_T_NOP && r.seq == 6);
    enc(TL_T_STATUS, 5, &st, sizeof(st));
    m.on_xfer(270, true, g_tx);
    CHECK(m.status().quota_rem == 412);
    CHECK(m.gate() == TL_LINK_OK);

    // ---- log_pending=5 pulls LOG_GET (READY wait 1000 ms) ----
    m.step(280, &r);
    CHECK(r.type == TL_T_LOG_GET && r.ready_1000 && r.seq == 7);
    enc(TL_T_NOP, 6, nullptr, 0);
    m.on_xfer(280, true, g_tx);

    // ---- LOG drain: two records, more pending; then drained dry ----
    tl_log_hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.next_seq = 41;
    hdr.count = 2;
    hdr.flags = 0x01;   // more pending
    uint8_t lbuf[512];
    memcpy(lbuf, &hdr, sizeof(hdr));
    tl_log_rec rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq = 39;
    rec.ts_ms = 1234;
    rec.level = 2;
    rec.tag_len = 3;
    memcpy(rec.tag, "abc", 3);
    rec.msg_len = 4;
    memcpy(rec.msg, "xyzw", 4);
    memcpy(lbuf + sizeof(hdr), &rec, sizeof(rec));
    rec.seq = 40;
    memcpy(lbuf + sizeof(hdr) + sizeof(rec), &rec, sizeof(rec));
    m.step(290, &r);
    CHECK(r.type == TL_T_LOG_GET && r.seq == 8);
    enc(TL_T_LOG_GET, 7, lbuf, (uint16_t)(sizeof(hdr) + 2 * sizeof(rec)));
    m.on_xfer(290, true, g_tx);
    CHECK(g_log_recs == 2);
    CHECK(g_log_gaps == 0);
    CHECK(m.log_next_seq() == 41);
    m.step(300, &r);
    CHECK(r.type == TL_T_LOG_GET && r.seq == 9);
    tl_log_hdr dry;
    memset(&dry, 0, sizeof(dry));
    dry.next_seq = 42;
    dry.count = 0;
    dry.flags = 0;
    enc(TL_T_LOG_GET, 8, &dry, sizeof(dry));
    m.on_xfer(300, true, g_tx);
    CHECK(!m.log_draining());       // quiet until the next STATUS

    // ---- STATUS refresh, then the ~1 Hz TRACK_GET ----
    st.log_pending = 0;
    st.uptime_s = 110;
    m.step(600, &r);
    CHECK(r.type == TL_T_STATUS && r.seq == 10);
    enc(TL_T_LOG_GET, 9, nullptr, 0);      // LOG_GET answer: OK
    m.on_xfer(600, true, g_tx);
    m.step(1000, &r);
    CHECK(r.type == TL_T_STATUS && r.seq == 11);   // 250 ms cadence first
    enc(TL_T_STATUS, 10, &st, sizeof(st));
    m.on_xfer(1000, true, g_tx);
    m.step(1010, &r);
    CHECK(r.type == TL_T_TRACK_GET && r.seq == 12);
    enc(TL_T_STATUS, 11, &st, sizeof(st));
    m.on_xfer(1010, true, g_tx);
    m.step(1100, &r);
    CHECK(r.type == TL_T_NOP && r.seq == 13);
    tl_track_data td;
    memset(&td, 0, sizeof(td));
    td.state = TL_ST_TRACKING;
    td.seq = 3;
    td.flags = TL_F_HAS_CARRIER;
    strcpy(td.carrier_icao, "UAL");
    enc(TL_T_TRACK_GET, 12, &td, sizeof(td));   // TRACK_DATA home
    m.on_xfer(1100, true, g_tx);
    CHECK(m.has_track() && m.track().seq == 3);
    CHECK(m.local_last_seq() == 3);

    // ---- DOWN button: TRACK_REFRESH (honored, never auto-retried) ----
    m.step(2000, &r);
    CHECK(r.type == TL_T_STATUS && r.seq == 14);
    enc(TL_T_STATUS, 13, &st, sizeof(st));
    m.on_xfer(2000, true, g_tx);
    m.step(2010, &r);
    CHECK(r.type == TL_T_TRACK_GET && r.seq == 15);
    enc(TL_T_STATUS, 14, &st, sizeof(st));
    m.on_xfer(2010, true, g_tx);
    m.request_refresh();
    m.step(2100, &r);
    CHECK(r.type == TL_T_TRACK_REFRESH && r.seq == 16);
    enc(TL_T_TRACK_GET, 15, nullptr, 0);   // the poll's answer: OK
    m.on_xfer(2100, true, g_tx);
    m.step(2110, &r);
    CHECK(r.type == TL_T_NOP && r.seq == 17);   // refresh ack trails
    enc(TL_T_TRACK_REFRESH, 16, nullptr, 0, TL_S_OK);
    m.on_xfer(2110, true, g_tx);
    CHECK(g_refresh_acks == 1);
    m.request_refresh();    // a second press inside the guard: the
    m.step(2200, &r);       // master waits for its window
    CHECK(r.type != TL_T_TRACK_REFRESH);
    enc(TL_T_NOP, 18, nullptr, 0);
    m.on_xfer(2200, true, g_tx);

    // ---- the ESP rebooted: uptime backwards -> re-HELLO ----
    tl_status_resp st2 = st;
    st2.uptime_s = 40;      // 110 -> 40: the ESP rebooted
    m.step(3100, &r);
    CHECK(r.type == TL_T_STATUS && r.seq == 19);
    enc(TL_T_NOP, 17, nullptr, 0);
    m.on_xfer(3100, true, g_tx);
    m.step(3200, &r);
    CHECK(r.type == TL_T_TRACK_GET && r.seq == 20);
    enc(TL_T_STATUS, 19, &st2, sizeof(st2));
    m.on_xfer(3200, true, g_tx);
    CHECK(m.gate() == TL_LINK_DOWN);   // data ops refused till HELLO
    m.step(3300, &r);
    CHECK(r.type == TL_T_HELLO && r.seq == 21);
    enc(TL_T_TRACK_GET, 20, nullptr, 0);
    m.on_xfer(3300, true, g_tx);
    m.step(3400, &r);
    CHECK(r.type == TL_T_NOP && r.seq == 22);
    enc(TL_T_HELLO, 21, &hh, sizeof(hh));
    m.on_xfer(3400, true, g_tx);
    CHECK(m.gate() == TL_LINK_OK);

    // ---- INCOMPATIBLE: CFG/TRACK refused at the link layer (§10) ----
    tl_hello_resp bad = make_hello();
    bad.proto_major = 2;
    m.request_hello();
    m.step(50000, &r);
    CHECK(r.type == TL_T_HELLO && r.seq == 23);
    enc(TL_T_NOP, 22, nullptr, 0);
    m.on_xfer(50000, true, g_tx);
    m.step(50500, &r);              // (the retry fires; the answer to
    enc(TL_T_HELLO, 23, &bad, sizeof(bad));   // seq 23 rides along)
    m.on_xfer(50500, true, g_tx);
    CHECK(m.gate() == TL_LINK_INCOMPATIBLE);
    m.request_refresh();
    m.step(51000, &r);
    CHECK(r.type != TL_T_TRACK_REFRESH);
    m.step(60000, &r);   // even long past all cadences: no TRACK/CFG
    CHECK(r.type != TL_T_TRACK_GET && r.type != TL_T_CFG_SET);

    // ---- stale frames (unmatched seq) are counted, not dispatched ----
    m.request_hello();
    m.step(61000, &r);
    CHECK(r.type == TL_T_HELLO && r.seq == 27);
    enc(TL_T_NOP, 26, nullptr, 0);
    m.on_xfer(61000, true, g_tx);
    m.step(61500, &r);
    enc(TL_T_HELLO, (uint16_t)(r.seq + 7), &hh, sizeof(hh));  // foreign seq
    m.on_xfer(61500, true, g_tx);
    CHECK(m.stats().stale_frames >= 1);
    CHECK(m.gate() == TL_LINK_DOWN);   // the wrong-frame HELLO never landed

    // ---- throttling: after 3 failed passes the xfer rate drops ----
    TlMaster m2(hooks);
    Req r2;
    for (int i = 0; i < 3; ++i) {
            m2.step((uint32_t)(1000 * i), &r2);
        m2.on_xfer((uint32_t)(1000 * i), false, nullptr);
    }
    m2.step(3000, &r2);
    CHECK(!r2.skip);
    m2.step(3100, &r2);          // inside the 250 ms throttle window
    CHECK(r2.skip);
    m2.step(3300, &r2);
    CHECK(!r2.skip);

    // ---- ring-jam recovery (the post-flash wedge, paid 3x): failed
    // xfers leave their pendings; the ring must evict-oldest so the
    // newest request stays matchable and the gate can recover ----
    {
        TlMaster m3(hooks);
        Req r3;
        m3.step(0, &r3);                       // HELLO, seq 1
        CHECK(r3.type == TL_T_HELLO);
        // five unanswered transactions past the fail-throttle (250 ms
        // spacing so the scheduler keeps sending) fill the 4-slot ring
        for (int i = 0; i < 5; ++i) {
            uint32_t t = (uint32_t)(300 * (i + 1));
            m3.step(t, &r3);                   // filler NOPs
            CHECK(!r3.skip);
            m3.on_xfer(t, false, nullptr);     // fail: pending stays
        }
        CHECK(m3.stats().ring_evicts >= 1);
        // the peer comes back: the response to the NEWEST request must
        // match even though older pendings were evicted
        m3.step(1800, &r3);                    // next send
        uint16_t newest = r3.seq;
        enc(TL_T_NOP, newest, nullptr, 0);     // filler answers newest
        m3.on_xfer(1800, true, g_tx);
        // and the HELLO retry lands: gate recovers without a chip reset
        m3.step(2400, &r3);
        CHECK(r3.type == TL_T_HELLO);
        enc(TL_T_HELLO, r3.seq, &hh, sizeof(hh));
        m3.on_xfer(1200, true, g_tx);
        CHECK(m3.gate() == TL_LINK_OK);
        CHECK(m3.stats().stale_frames < 100);  // no permanent stale storm
    }

    return report("test_master");
}
