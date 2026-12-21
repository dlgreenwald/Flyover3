// layout.h — port of matrix/layout.py, geometry subset only: the
// haversine + route-progress math the picker and composer use. The
// type-label/display math stayed on the M4.
#pragma once

#include <string>

#include "common.h"

namespace m3 {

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

}  // namespace m3
