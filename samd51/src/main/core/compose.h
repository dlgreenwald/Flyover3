// compose.h — port of matrix/compose.py: the single source of display
// decisions, as a backend-agnostic draw list. Both the device renderer
// (Protomatter) and any host-side consumer consume these commands.
//
//   ("icon",  spec, x, y, tint)   icons.py spec; tint recolors
//                                 2-color specs (has_tint=false: as
//                                 authored)
//   ("scroll", text)              line-1 type text (full); each
//                                 backend animates its own way
//   ("text",  s, x, y, rgb)
//   ("line",  x0, y0, x1, y1, rgb)
//
// Commands are appended to a caller-owned vector (capacity reused
// across frames). The route-arc segments are constant geometry,
// computed once.
#pragma once

#include <vector>

#include "common.h"
#include "icons.h"

namespace m2 {

constexpr int kArcSteps = 12;
// one extra: the quota-countdown overlay uses its own texts
std::vector<DrawCmd>& arc_segments();   // built once at first use

// Draw list for one frame of the display. data_slot rotates the
// cycling data readout (one metric per slot). A backoff wait (until_s
// >= now, status) overrides the banner/readout with a pinned countdown.
// matrix3: `backoff_label` (optional) replaces the "HTTP %d" reason
// line — the nine TL_ST_* states show their own reason text (§18).
void compose(const FlightState* state, int data_slot, double now,
             double backoff_until_s, int backoff_status,
             const char* backoff_label, std::vector<DrawCmd>* out);

}  // namespace m2
