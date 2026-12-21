// target.cpp — the hysteresis half of target selection (the ranking
// itself is pick.cpp's branch-and-bound port).
#include "target.h"

namespace m3 {

// (exported — see target.h)
uint32_t ac_hex_id(const Aircraft& ac) {
    std::string s = upper(strip(str_of(ac.hex)));
    if (s.empty() || s.size() > 8) return 0;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return 0;
    return (uint32_t)strtoul(s.c_str(), nullptr, 16);
}

namespace {

double dist_of(const Aircraft& ac) {
    return isnum(ac.dst) ? ac.dst : NaN;
}

}  // namespace

int pick_target(const std::vector<Aircraft>& ranked, uint32_t cur_hex,
                double cur_dist, const char* watch_cs) {
    if (ranked.empty()) return -1;
    std::string watch = upper(strip(watch_cs ? watch_cs : ""));
    // watch_cs overrides everything: the preferred callsign present in
    // this roster wins outright
    if (!watch.empty()) {
        for (size_t i = 0; i < ranked.size(); ++i) {
            std::string cs = upper(strip(str_of(ranked[i].flight)));
            if (cs == watch) return (int)i;
        }
    }
    int cur_idx = -1;
    if (cur_hex != 0) {
        for (size_t i = 0; i < ranked.size(); ++i)
            if (ac_hex_id(ranked[i]) == cur_hex) cur_idx = (int)i;
    }
    // never switch while the current target is visible, unless a
    // better-ranked challenger is roughly 20 % closer
    if (cur_idx >= 0) {
        double have = isnum(cur_dist) ? cur_dist : NaN;
        for (int j = 0; j < cur_idx; ++j) {
            double d = dist_of(ranked[j]);
            if (isnum(have) && isnum(d) && d < 0.8 * have) return j;
        }
        return cur_idx;
    }
    return 0;                              // best-ranked candidate
}

}  // namespace m3
