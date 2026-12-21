// link_master.h — the M4's SPI link master (SPEC §4/§5/§10/§11).
//
// Split in two so the orchestration logic is host-testable:
//
//   TlMaster   — PURE: the request scheduler, the response dispatcher,
//                the compatibility gate, the CFG push/convergence
//                logic, the LOG sink bookkeeping and the failure
//                ladder's inputs. No Arduino headers.
//   LinkMaster — DEVICE: link_xfer() (the ONLY SPI code, the only
//                waits — READY-high 50/1000 ms, transfer, READY-low
//                2 ms, all bounded), one transaction per loop pass,
//                the EN pulse state machine and the watchdog-free
//                wiring of TlMaster to the hardware.
//
// Protocol shape (§4): the ESP preloads its response before CS falls,
// so responses trail requests by one transaction. The master sends at
// most one request per pass and dispatches the trailing response by
// its echoed seq.
#pragma once
#include <stdint.h>

#include "tb_link/link.h"
#include "core/gate.h"
#include "core/ladder.h"

namespace tlm {

// ---- pure orchestrator ---------------------------------------------------

struct MasterHooks {
    // one drained LOG record (len fields are the on-wire lengths)
    void (*on_log_rec)(void* ctx, uint16_t seq, uint32_t ts_ms,
                       uint8_t level, const char* tag, uint8_t tag_len,
                       const char* msg, uint8_t msg_len);
    // a LOG sequence gap: [a+1 .. b-1] lost
    void (*on_log_gap)(void* ctx, uint16_t a, uint16_t b, uint16_t lost);
    // TRACK_REFRESH answer (0xA2, possibly a decline) — honored, never
    // auto-retried (§ D7)
    void (*on_refresh_ack)(void* ctx, uint8_t status);
    // the first link-sink line on connect: "adsb-tracker <ver> (<build>) proto M.m"
    void (*on_banner)(void* ctx, const tl_hello_resp& h);
    void* ctx;
};

// The M4's own STATUS-request telemetry (informational; §8.2).
struct LocalState {
    uint32_t uptime_s = 0;
    uint8_t display_state = 0;
    uint8_t brightness = 255;
    uint32_t free_ram = 0;
    uint16_t last_track_seq = 0;
};

// What the device shell must do this pass.
struct Req {
    uint8_t type = TL_T_NOP;
    uint16_t seq = 0;              // the master's sequence for this request
    uint16_t len = 0;              // payload bytes to send
    uint8_t payload[256] = {};     // large enough for tl_cfg (180 B)
    bool ready_1000 = false;       // log-dump draining: READY wait 1000 ms
    bool skip = false;             // throttle: no transaction this pass
};

struct MasterStats {
    uint32_t xfer_fails = 0;       // no valid response this pass
    uint32_t stale_frames = 0;     // framed response, unmatched seq
    uint32_t tx_frames = 0;
    uint32_t resp_frames = 0;
    uint32_t ring_evicts = 0;      // pending ring overflow evictions
};

class TlMaster {
public:
    explicit TlMaster(const MasterHooks& hooks = MasterHooks())
        : hooks_(hooks) {}

    // -- wiring ------------------------------------------------------------
    void set_local(const LocalState& l) { local_ = l; }
    void set_cfg(const tl_cfg& c);             // marks dirty (a change)
    bool cfg_dirty() const { return cfg_dirty_; }

    // button edges (§ D7)
    void request_refresh() { refresh_wanted_ = true; }

    // link re-establishment (boot, bridge exit, EN pulse): re-HELLO
    void request_hello();

    const tl_hello_resp& hello() const { return hello_; }
    const tl_status_resp& status() const { return status_; }
    const tl_track_data& track() const { return track_; }
    bool has_track() const { return has_track_; }
    tl_link_state gate() const { return gate_; }
    const MasterStats& stats() const { return stats_; }
    Ladder& ladder() { return ladder_; }
    const Ladder& ladder() const { return ladder_; }

    // test observability
    uint16_t log_next_seq() const { return log_next_seq_; }
    bool log_draining() const { return draining_; }
    uint16_t local_last_seq() const { return local_.last_track_seq; }

    // -- one pass ------------------------------------------------------------
    // Decides the ONE request for this pass (NOP filler when nothing
    // is due). Call at most once per loop pass; the shell performs
    // exactly one link_xfer with it.
    void step(uint32_t now_ms, Req* out);

    // Dispatches the trailing response frame (already transferred).
    // `transferred` = the SPI pass completed and the frame decoded;
    // when false the pass counts as a failed poll for the ladder.
    void on_xfer(uint32_t now_ms, bool transferred, const uint8_t* rx);

private:
    void send(uint8_t type, const void* payload, uint16_t len, uint32_t now,
              Req* out, bool log_dump = false);
    void build_status_req(tl_status_req* sr);
    void dispatch(uint32_t now_ms, const tl_hdr& h, const uint8_t* payload,
                  uint16_t len, uint8_t req_type);
    void handle_hello(uint32_t now_ms, const uint8_t* p, uint16_t len);
    void handle_status(uint32_t now_ms, const uint8_t* p, uint16_t len);
    void handle_track(uint32_t now_ms, const uint8_t* p, uint16_t len);
    void handle_cfg_ack(uint32_t now_ms, const uint8_t* p, uint16_t len);
    void handle_log(uint32_t now_ms, const uint8_t* p, uint16_t len);
    bool data_ops_allowed() const { return gate_allows_data(gate_); }
    bool converged(uint32_t status_crc) const {
        return status_crc == cfg_crc_ || status_crc == ack_crc_;
    }

    MasterHooks hooks_;
    LocalState local_;
    Ladder ladder_;
    MasterStats stats_;

    tl_hello_resp hello_{};
    tl_status_resp status_{};
    tl_track_data track_{};
    bool has_track_ = false;
    tl_link_state gate_ = TL_LINK_DOWN;

    uint16_t seq_ = 1;
    // pending requests: responses trail by one transaction, so a frame
    // must be matched to the request that PRODUCED it (§4)
    struct Pending {
        uint16_t seq = 0;
        uint8_t type = TL_T_NOP;
        bool used = false;
    };
    Pending pending_[4];

    uint32_t last_status_ms_ = 0;
    uint32_t last_track_ms_ = 0;
    uint32_t last_hello_ms_ = 0;
    uint32_t last_xfer_ms_ = 0;
    uint32_t last_bad_ms_ = 0;

    tl_cfg cfg_{};                 // the packed blob we want the ESP to run
    uint32_t cfg_crc_ = 0;
    uint32_t ack_crc_ = 0;         // the CFG_ACK's applied_crc
    bool cfg_dirty_ = true;        // converged via STATUS.cfg_crc
    uint32_t last_cfg_ms_ = 0;

    bool refresh_wanted_ = false;
    uint32_t last_refresh_ms_ = 0;
    uint32_t refresh_earliest_ms_ = 0;

    // LOG sink bookkeeping (§13)
    uint16_t log_next_seq_ = 0;
    uint16_t last_log_seq_ = 0;
    bool log_seen_ = false;
    bool draining_ = false;

    bool hello_pending_ = true;    // a HELLO is in flight / wanted
    uint32_t fail_streak_ = 0;     // consecutive xfer passes w/o response
    bool log_quiet_ = false;       // drained dry: wait for a fresh STATUS
    bool hello_attempted_ = false; // the boot HELLO went out once
};

}  // namespace tlm
