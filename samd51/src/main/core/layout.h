// layout.h — port of matrix/layout.py: pure geometry + type-label math.
#pragma once

#include <string>

#include "common.h"

namespace m2 {

// haversine + route progress
double haversine_nm(double a_lat, double a_lon, double b_lat, double b_lon);

// (pct, confirmed): geometric progress with the detour gate; pct NaN
// and confirmed=false unless the route passes the gate.
struct RoutePct {
    double pct;
    bool confirmed;
};
RoutePct pct_of_route(double pos_lat, double pos_lon,
                      const Airport* origin, const Airport* dest,
                      double tolerance = kDetourTolerance);

double seconds_to_ground(double alt, double rate);
bool landing_imminent(double alt, double gs, double rate,
                      double alt_ft = 1500.0, double window_s = 120.0);

// arc / range-line plane positions (matrix/layout.py)
struct ArcGeom {
    int x0, x1, base_y, apex;
};
constexpr ArcGeom kArc{2, 61, 31, 5};
struct Pt {
    double x, y;
};
Pt arc_point(double pct, const ArcGeom& a = kArc);
Pt range_line_point(double frac, double range_val);
int range_label_x(double range_val);

// plane stamp rect, clamped into line 2
struct Rect {
    int left, top;
};
Rect plane_rect(double cx, double cy, int size, int top_limit = kLine2Y,
                int bottom_limit = kHeight);

// ---- type-label math -------------------------------------------------------
// Fold a harvested maker+model label into display form (the maker
// abbreviated, variant noise dropped). `code` checks the curated
// nickname table first. Returns "" when nothing usable survives.
std::string normalize_type(const std::string& label, int width = kTextChars,
                           const std::string& code = "");

// Word-aware frames for the type line: whole words per frame, greedy
// packed; overlong words get one frame (vowel-drop or hard cut).
std::vector<std::string> type_pages(const std::string& label,
                                    int width = kTextChars);

// Cyclic width-char window over `text` + two-space gap.
std::string marquee(const std::string& text, int index,
                    int width = kTextChars);

}  // namespace m2
