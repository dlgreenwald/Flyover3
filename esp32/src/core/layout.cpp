// layout.cpp — port of matrix/layout.py, geometry subset (the display
// type-label math lives on the M4; nothing here renders anything).
#include "layout.h"

#include <cmath>

namespace m3 {

double haversine_nm(double a_lat, double a_lon, double b_lat, double b_lon) {
    double p1 = a_lat * 3.14159265358979323846 / 180.0;
    double p2 = b_lat * 3.14159265358979323846 / 180.0;
    double dp = p2 - p1;
    double dl = (b_lon - a_lon) * 3.14159265358979323846 / 180.0;
    double sd = std::sin(dp / 2), sl = std::sin(dl / 2);
    double h = sd * sd + std::cos(p1) * std::cos(p2) * sl * sl;
    double s = std::sqrt(h);
    if (s > 1.0) s = 1.0;  // Python min(1.0, ...)
    return 2 * kREarthNm * std::asin(s);
}

RoutePct pct_of_route(double pos_lat, double pos_lon, const Airport* origin,
                      const Airport* dest, double tolerance) {
    RoutePct out{NaN, false};
    if (!origin || !dest) return out;
    if (!isnum(pos_lat) || !isnum(pos_lon) || !isnum(origin->lat) ||
        !isnum(origin->lon) || !isnum(dest->lat) || !isnum(dest->lon))
        return out;
    double d_od = haversine_nm(origin->lat, origin->lon, dest->lat, dest->lon);
    double d_flown = haversine_nm(origin->lat, origin->lon, pos_lat, pos_lon);
    double d_rem = haversine_nm(pos_lat, pos_lon, dest->lat, dest->lon);
    bool gate = d_od > 0 && d_flown + d_rem <= tolerance * d_od;
    if (!gate) return out;
    double pct = 100.0 * d_flown / (d_flown + d_rem);
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    out.pct = pct;
    out.confirmed = true;
    return out;
}

double seconds_to_ground(double alt, double rate) {
    if (!isnum(alt) || !isnum(rate) || rate >= -50.0) return NaN;
    return alt / std::fabs(rate) * 60.0;
}

bool landing_imminent(double alt, double gs, double rate, double alt_ft,
                      double window_s) {
    if (!isnum(alt)) return false;
    double g = isnum(gs) ? gs : 0.0;  // Python (gs or 0)
    if (alt < 100.0 && g < 60.0) return true;  // effectively on the ground
    if (alt > alt_ft) return false;
    double t = seconds_to_ground(alt, rate);
    return isnum(t) && t <= window_s;
}

}  // namespace m3
