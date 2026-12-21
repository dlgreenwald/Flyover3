// target.h — target selection: the ported branch-and-bound ranking
// (pick.h) plus the SPEC §12 hysteresis — never switch while the
// current target is visible; a challenger must be roughly 20 % closer;
// watch_cs overrides. Pure C++17 (host-testable).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "common.h"

namespace m3 {

// The feed's hex is lowercase hex ("a4b3c2"); parse to a u32 identity
// (the TRACK_DATA.hex field). 0 when the field is missing/garbled.
uint32_t ac_hex_id(const Aircraft& ac);

// Choose the tracked target from the ranked (best-cheap-first)
// candidate list.
//
//   watch_cs set + present  -> that callsign wins outright
//   current target present  -> keep it unless some better-ranked
//                              candidate is <80 % of its distance
//   otherwise               -> the best-ranked candidate
//
// Returns the chosen index into `ranked`, or -1 when the list is
// empty. cur_hex/cur_dist describe the currently held target.
int pick_target(const std::vector<Aircraft>& ranked, uint32_t cur_hex,
                double cur_dist, const char* watch_cs);

// "N123AB"-shaped callsign (the route chain's shape gate).
bool n_tail(const std::string& callsign);

// Track data seq rule: the seq bumps only when the tracked target
// changes (hex identity), SPEC §8.4.
inline bool target_changed(uint32_t prev_hex, uint32_t new_hex) {
    return prev_hex != new_hex;
}

}  // namespace m3
