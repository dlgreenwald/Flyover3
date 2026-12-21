// circling.cpp — port of matrix/circling.py: time-boxed bans for
// airframes that loiter nearby. RAM-only: a restart clears bans.
#include "circling.h"

#include <algorithm>
#include <cmath>

#include "layout.h"
#include "pick.h"

namespace m3 {

static std::string hex_of(const Aircraft& ac) {
    return strip(str_of(ac.hex));
}

// Python (r or hex or "?").strip()
static std::string tail_of(const Aircraft& ac) {
    std::string t = strip(str_of(ac.reg));
    if (t.empty()) t = strip(str_of(ac.hex));
    if (t.empty()) t = "?";
    return t;
}

CirclingWatch::CirclingWatch(double dwell_s, double ttl, double cap)
    : dwell_s_(dwell_s), ttl_(ttl), cap_(cap) {}

// Accrue dwell for everyone in range; ban loiterers. Returns the bans
// that fired this pass.
std::vector<BanFired> CirclingWatch::update(const std::vector<Aircraft>& roster,
                                            double now_s) {
    // who is here this pass
    std::map<std::string, char> here;
    for (const Aircraft& ac : roster) {
        std::string h = hex_of(ac);
        if (!h.empty()) here[h] = 1;
    }
    // left the area: reset that airframe's clock
    for (auto it = dwell_.begin(); it != dwell_.end();) {
        if (!here.count(it->first))
            it = dwell_.erase(it);
        else
            ++it;
    }
    std::vector<BanFired> fired;
    for (const Aircraft& ac : roster) {
        std::string h = hex_of(ac);
        if (h.empty()) continue;
        auto it = dwell_.find(h);
        if (it == dwell_.end()) it = dwell_.emplace(h, now_s).first;
        double first = it->second;
        if (now_s - first < dwell_s_) continue;
        auto ub = until_.find(h);
        if (ub != until_.end() && ub->second > now_s) continue;  // banned
        double alt = ac_alt(ac);
        double gs = isnum(ac.gs) ? ac.gs : NaN;
        double rate = ac_rate(ac);
        if (landing_imminent(alt, gs, rate))
            continue;  // landing approach, not circling
        int n = 1;
        auto sb = strikes_.find(h);
        if (sb != strikes_.end()) n = sb->second + 1;
        double span = std::min(cap_, ttl_ * std::pow(2.0, n - 1));
        until_[h] = now_s + span;
        strikes_[h] = n;
        fired.push_back({tail_of(ac), span, n});
    }
    // lazy expiry
    for (auto it = until_.begin(); it != until_.end();) {
        if (it->second <= now_s)
            it = until_.erase(it);
        else
            ++it;
    }
    return fired;
}

// Candidates still available for tracking.
std::vector<Aircraft> CirclingWatch::allowed(
    const std::vector<Aircraft>& roster, double now_s) const {
    if (until_.empty()) return roster;
    std::vector<Aircraft> out;
    for (const Aircraft& ac : roster) {
        std::string h = hex_of(ac);
        auto it = until_.find(h);
        if (it == until_.end() || it->second <= now_s) out.push_back(ac);
    }
    return out;
}

}  // namespace m3
