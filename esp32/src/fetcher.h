// fetcher.h — the core-0 fetch pipeline (SPEC §12): WiFi join with
// backoff, SNTP, the adsb.lol fetch cadence + quota pacer + widening,
// the streaming scanner, the ported branch-and-bound picker with the
// SPEC hysteresis, the route chain, and the snapshot publish.
#pragma once

#include "link.h"

namespace dev {

void fetcher_start();

// ---- link-task service surface ---------------------------------------------
// CFG_SET: the link task validates (pure m3::cfg_validate) and hands the
// NORMALIZED blob over; the fetcher persists it in NVS (flash writes
// never happen in the link task) and applies it.

struct CfgReq {
    tl_cfg cfg;          // normalized copy
    uint32_t crc;        // crc of the RECEIVED blob (what the M4 compares)
    uint8_t ack_flags;   // bit0 adjusted
};

bool fetcher_submit_cfg(const CfgReq& req);
// Waits for the apply result of the outstanding CFG request (single
// one in flight — the link task is single-threaded). *status is a
// TL_S_* code; TL_S_OK on success.
bool fetcher_wait_cfg(uint32_t crc, uint8_t* status, uint32_t timeout_ms);

// TRACK_REFRESH: accepted requests land here; the policy (decline vs
// accept) lives in the link task using the shared telemetry.
void fetcher_request_refresh();

// config accessors for the link task (the normalized, running cfg):
bool fetcher_log_link();          // cfg.flags bit2
uint16_t fetcher_min_interval_s();

}  // namespace dev
