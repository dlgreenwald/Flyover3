// link_master.cpp — the M4's SPI link master, pure orchestration half.
#include "link_master.h"

#include <string.h>

#include "core/cfg_map.h"

namespace tlm {

static const uint32_t kStatusPeriodMs = 250;
static const uint32_t kTrackPeriodMs = 1000;
static const uint32_t kHelloRetryMs = 500;
static const uint32_t kCfgRetryMs = 1000;
static const uint32_t kRefreshGuardMs = 5000;
static const uint32_t kFailThrottleMs = 250;  // xfer pacing while the
                                              // ESP is not answering

void TlMaster::set_cfg(const tl_cfg& c) {
    uint32_t crc = cfg_crc(c);
    if (crc == cfg_crc_ && !cfg_dirty_) return;
    cfg_ = c;
    cfg_crc_ = crc;
    cfg_dirty_ = true;
}

void TlMaster::request_hello() {
    hello_pending_ = true;
    // refuse data ops until the new HELLO re-verifies the peer
    gate_ = TL_LINK_DOWN;
}

void TlMaster::build_status_req(tl_status_req* sr) {
    memset(sr, 0, sizeof(*sr));
    sr->uptime_s = local_.uptime_s;
    sr->display_state = local_.display_state;
    sr->brightness = local_.brightness;
    sr->free_ram = local_.free_ram;
    sr->last_track_seq = local_.last_track_seq;
}

void TlMaster::send(uint8_t type, const void* payload, uint16_t len,
                    uint32_t now, Req* out, bool log_dump) {
    *out = Req{};
    out->type = type;
    out->len = len;
    out->ready_1000 = log_dump;
    out->seq = seq_;
    if (len) memcpy(out->payload, payload, len);
    bool slot = false;
    for (Pending& p : pending_) {
        if (!p.used) {
            p.seq = seq_;
            p.type = type;
            p.used = true;
            slot = true;
            break;
        }
    }
    if (!slot) {
        // ring full of unanswered pendings (e.g. the peer rebooted under
        // us): evict the oldest, or every response would be unmatched
        // forever and the gate could never recover
        int oi = 0;
        for (int i = 1; i < 4; ++i)
            if ((uint16_t)(pending_[oi].seq - pending_[i].seq) < 0x8000u)
                oi = i;
        pending_[oi].seq = seq_;
        pending_[oi].type = type;
        pending_[oi].used = true;
        stats_.ring_evicts++;
    }
    seq_ = (uint16_t)(seq_ + 1);
    stats_.tx_frames++;
    (void)now;
}

void TlMaster::step(uint32_t now_ms, Req* out) {
    *out = Req{};

    // throttle when the ESP is not answering: a failing xfer burns
    // its 50 ms READY timeout, so back off to 250 ms per attempt
    if (fail_streak_ >= 3 && last_xfer_ms_ &&
        now_ms - last_xfer_ms_ < kFailThrottleMs) {
        out->skip = true;  // shell performs no transaction this pass
        return;
    }

    // ---- what to send this pass (one request per transaction) ----
    if (hello_pending_ &&
        (!hello_attempted_ || now_ms - last_hello_ms_ >= kHelloRetryMs)) {
        send(TL_T_HELLO, nullptr, 0, now_ms, out);
        hello_attempted_ = true;
        last_hello_ms_ = now_ms;
        last_xfer_ms_ = now_ms;
        return;
    }
    if (data_ops_allowed()) {
        // CFG first: every key applies live through it (§3.1). The
        // first push goes immediately after HELLO; retries are 1 s apart.
        if (cfg_dirty_ &&
            (last_cfg_ms_ == 0 || now_ms - last_cfg_ms_ >= kCfgRetryMs)) {
            send(TL_T_CFG_SET, &cfg_, sizeof(cfg_), now_ms, out);
            last_cfg_ms_ = now_ms;
            last_xfer_ms_ = now_ms;
            return;
        }
        if (refresh_wanted_ &&
            (now_ms >= refresh_earliest_ms_)) {
            if (hello_.caps & TL_CAP_TRACK_REFRESH) {
                send(TL_T_TRACK_REFRESH, nullptr, 0, now_ms, out);
                last_refresh_ms_ = now_ms;
                refresh_earliest_ms_ = now_ms + kRefreshGuardMs;
            }
            refresh_wanted_ = false;  // consumed: honored its decline
            last_xfer_ms_ = now_ms;
            return;
        }
        if (now_ms - last_status_ms_ >= kStatusPeriodMs) {
            tl_status_req sr;
            build_status_req(&sr);
            send(TL_T_STATUS, &sr, sizeof(sr), now_ms, out);
            last_status_ms_ = now_ms;
            last_xfer_ms_ = now_ms;
            return;
        }
        if ((status_.log_pending > 0 || draining_) && !log_quiet_ &&
            (hello_.caps & TL_CAP_LOG)) {
            tl_log_req lr;
            lr.since_seq = log_next_seq_;
            lr.level_min = 0;
            lr.max_records = 20;
            send(TL_T_LOG_GET, &lr, sizeof(lr), now_ms, out, true);
            last_xfer_ms_ = now_ms;
            return;
        }
        if (now_ms - last_track_ms_ >= kTrackPeriodMs) {
            send(TL_T_TRACK_GET, nullptr, 0, now_ms, out);
            last_track_ms_ = now_ms;
            last_xfer_ms_ = now_ms;
            return;
        }
    }
    // filler: pipelines the previous request's response home (§4)
    send(TL_T_NOP, nullptr, 0, now_ms, out);
    last_xfer_ms_ = now_ms;
}

void TlMaster::on_xfer(uint32_t now_ms, bool transferred,
                       const uint8_t* rx) {
    if (!transferred || !rx) {
        stats_.xfer_fails++;
        fail_streak_++;
        ladder_.on_fail(now_ms);
        return;   // the pending stays: its response legitimately trails
    }
    tl_hdr h;
    const uint8_t* payload = nullptr;
    uint16_t len = 0;
    int rc = tl_frame_decode(rx, TL_FRAME_SIZE, &h, &payload, &len);
    if (rc != 0) {
        // all-zero / all-0xFF / bad CRC: no valid response this pass
        stats_.xfer_fails++;
        fail_streak_++;
        ladder_.on_fail(now_ms);
        return;
    }
    stats_.resp_frames++;
    fail_streak_ = 0;

    // alive: any valid framed response clears the ladder's streaks
    ladder_.on_success();

    // the response trails by one transaction: match the echoed seq to
    // the request that produced it
    int idx = -1;
    for (int i = 0; i < 4; ++i) {
        if (pending_[i].used && pending_[i].seq == h.seq) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        stats_.stale_frames++;
        return;  // late/duplicate/foreign frame: discard silently
    }
    uint8_t req_type = pending_[idx].type;
    pending_[idx].used = false;

    dispatch(now_ms, h, payload, len, req_type);
}

void TlMaster::dispatch(uint32_t now_ms, const tl_hdr& h,
                        const uint8_t* payload, uint16_t len,
                        uint8_t req_type) {
    const uint8_t want = TL_R(req_type);
    if (h.type != want) {
        // a wrong-firmware slave answers ERR_TYPE to unknown types
        if (h.status == TL_S_ERR_TYPE) {
            if (gate_ != TL_LINK_NOT_TL) {
                gate_ = TL_LINK_NOT_TL;
                request_hello();  // keep poking: it may recover
            }
        }
        return;
    }
    switch (req_type) {
        case TL_T_HELLO:
            // §5 collision rule: a 0xFF frame is HELLO_RESP only when
            // status==OK and the seq matches (checked above)
            if (h.status == TL_S_OK) handle_hello(now_ms, payload, len);
            else { gate_ = TL_LINK_DOWN; }
            break;
        case TL_T_STATUS:
            if (h.status == TL_S_OK) handle_status(now_ms, payload, len);
            break;
        case TL_T_CFG_SET:
            if (h.status == TL_S_OK) handle_cfg_ack(now_ms, payload, len);
            else if (h.status == TL_S_ERR_CFG_VER) {
                // the peer rejects our version: refuse CFG until a
                // matching firmware shows up (never a reset loop)
                cfg_dirty_ = false;
            }
            break;
        case TL_T_TRACK_GET:
            if (h.status == TL_S_OK) handle_track(now_ms, payload, len);
            break;
        case TL_T_TRACK_REFRESH:
            // 0xA2 empty; the ESP may decline per quota policy —
            // honored, never retried by the button
            if (hooks_.on_refresh_ack)
                hooks_.on_refresh_ack(hooks_.ctx, h.status);
            break;
        case TL_T_LOG_GET:
            if (h.status == TL_S_OK) handle_log(now_ms, payload, len);
            else draining_ = false;
            break;
        default:
            break;
    }
}

void TlMaster::handle_hello(uint32_t now_ms, const uint8_t* p, uint16_t len) {
    if (len < sizeof(tl_hello_resp)) return;
    memcpy(&hello_, p, sizeof(tl_hello_resp));
    hello_pending_ = false;

    tl_link_state st = gate_hello(hello_);
    gate_ = st;
    if (st == TL_LINK_OK || st == TL_LINK_TOO_OLD) {
        cfg_dirty_ = true;  // always CFG_SET after a successful HELLO
        if (hooks_.on_banner) hooks_.on_banner(hooks_.ctx, hello_);
    }
    last_status_ms_ = now_ms;   // the STATUS cadence opens at +250 ms
    last_cfg_ms_ = 0;                            // CFG as soon as allowed
}

void TlMaster::handle_status(uint32_t now_ms, const uint8_t* p,
                             uint16_t len) {
    (void)now_ms;
    if (len < sizeof(tl_status_resp)) return;
    tl_status_resp st;
    memcpy(&st, p, sizeof(st));

    // reboot tell: uptime_s going backwards (§10) — compared against
    // the previously observed STATUS uptime
    if (status_.uptime_s > 60u && st.uptime_s < status_.uptime_s) {
        request_hello();
    }
    // identity drift: the ESP rebooted into a different image (§10) —
    // the STATUS poll's identity against the cached HELLO values
    if (!hello_pending_) {
        if (gate_rehello_needed(hello_, st)) request_hello();
    }
    status_ = st;
    log_quiet_ = false;   // fresh pending count available

    if (cfg_dirty_ && converged(st.cfg_crc)) cfg_dirty_ = false;
}

void TlMaster::handle_track(uint32_t now_ms, const uint8_t* p,
                            uint16_t len) {
    (void)now_ms;
    if (len < 160) return;  // we are a 160-byte reader (compat note)
    memset(&track_, 0, sizeof(track_));
    uint16_t take = len < sizeof(track_) ? len : (uint16_t)sizeof(track_);
    memcpy(&track_, p, take);
    if (len < sizeof(track_)) track_.flags &= ~(uint8_t)TL_F_HAS_CARRIER;
    // degrade without the cap: never trust carrier fields (§9)
    if (!(hello_.caps & TL_CAP_CARRIER)) track_.flags &= ~(uint8_t)TL_F_HAS_CARRIER;
    has_track_ = true;
    local_.last_track_seq = track_.seq;
}

void TlMaster::handle_cfg_ack(uint32_t now_ms, const uint8_t* p,
                              uint16_t len) {
    (void)now_ms;
    if (len < sizeof(tl_cfg_ack)) return;
    tl_cfg_ack ack;
    memcpy(&ack, p, sizeof(ack));
    ack_crc_ = ack.applied_crc;
    cfg_dirty_ = false;  // STATUS.cfg_crc confirms convergence
    if (ack.flags & 0x01) {
        // the ESP clamped/normalized something: its applied_crc is
        // the convergence identity from here on
        cfg_crc_ = ack.applied_crc;
    }
}

void TlMaster::handle_log(uint32_t now_ms, const uint8_t* p, uint16_t len) {
    (void)now_ms;
    if (len < sizeof(tl_log_hdr)) return;
    tl_log_hdr hdr;
    memcpy(&hdr, p, sizeof(hdr));
    log_next_seq_ = hdr.next_seq;
    draining_ = (hdr.flags & 0x01) != 0;
    if (!draining_ && hdr.count == 0)
        log_quiet_ = true;   // drained dry; wait for a fresh STATUS

    uint16_t count = hdr.count;
    const uint16_t max_count =
        (uint16_t)((len - sizeof(tl_log_hdr)) / sizeof(tl_log_rec));
    if (count > max_count) count = max_count;
    const uint8_t* r = p + sizeof(tl_log_hdr);
    for (uint16_t i = 0; i < count; ++i) {
        tl_log_rec rec;
        memcpy(&rec, r, sizeof(rec));
        r += sizeof(tl_log_rec);
        if (log_seen_ && rec.seq != (uint16_t)(last_log_seq_ + 1)) {
            uint16_t lost =
                (uint16_t)(rec.seq - last_log_seq_ - 1);
            if (lost && hooks_.on_log_gap)
                hooks_.on_log_gap(hooks_.ctx, last_log_seq_, rec.seq, lost);
        }
        last_log_seq_ = rec.seq;
        log_seen_ = true;
        uint8_t tag_n = rec.tag_len < TL_LOG_TAG_MAX ? rec.tag_len
                                                    : TL_LOG_TAG_MAX;
        uint8_t msg_n = rec.msg_len < TL_LOG_MSG_MAX ? rec.msg_len
                                                    : TL_LOG_MSG_MAX;
        if (hooks_.on_log_rec)
            hooks_.on_log_rec(hooks_.ctx, rec.seq, rec.ts_ms, rec.level,
                              rec.tag, tag_n, rec.msg, msg_n);
    }
}

}  // namespace tlm
