// compose.h — pure TRACK_DATA (0xA0) composition, SPEC §8.4.
// Absence is a sentinel, never zero (TL_ALT_UNKNOWN / TL_GS_UNKNOWN /
// TL_ETA_UNKNOWN / TL_PROGRESS_UNKNOWN / empty strings). The record is
// the 160-byte layout (type_label removed; steering 2026-12-20).
#pragma once

#include <string>
#include <vector>

#include "common.h"
#include "link.h"

namespace m3 {

// Everything the composer needs from the fetch cycle. (Pure struct —
// the fetcher assembles it; host tests script it.)
struct ComposeInputs {
    uint8_t state = TL_ST_NONE;
    uint16_t seq = 0;
    const Aircraft* ac = nullptr;         // may be null (no target)
    const Route* route = nullptr;         // may be null
    double obs_lat = NaN, obs_lon = NaN;  // observer position (bearing)
    const char* country = "";             // observer ISO country (unused
                                          // in the record; kept for parity)
    uint32_t now_epoch = 0;               // wall clock at compose time
    double last_fetch_epoch = NaN;        // last successful fetch
    uint16_t quota_rem = 0xFFFF;          // 0xFFFF unknown
    uint16_t poll_next_s = 0;
    uint8_t http_code = 0;                // 0 = last fetch OK
    int8_t rssi = 0;
    uint16_t query_range_nm10 = 0;        // the radius actually queried
                                          // (post-widening); 0 unknown
};

// TRACK_DATA.type: roster `t` when present, else the normalized
// 2–4 char alphanumeric `desc`, else "" (steering 2026-12-20).
std::string track_type_of(const Aircraft& ac);

// Initial bearing observer -> aircraft, degrees 0..359 (NaN when the
// position or the bearings inputs are unknown).
double bearing_deg(double obs_lat, double obs_lon, double ac_lat,
                   double ac_lon);

void compose_track(const ComposeInputs& in, tl_track_data* out);

}  // namespace m3
