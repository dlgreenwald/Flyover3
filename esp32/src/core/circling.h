// circling.h — port of matrix/circling.py: time-boxed bans for
// airframes that loiter nearby (a flight school aircraft otherwise
// pins the display for hours; proximity + low altitude is exactly
// what cheap_score rewards).
//
// Semantics (same as the POC): dwell accrues for any airframe in
// range on every good poll; an unbroken DWELL_S presence fires a ban
// and repeat offenses escalate (ttl, 2*ttl, 4*ttl...) capped at
// BAN_CAP_S; leaving the area resets the clock; strikes survive ban
// expiry; landing approaches are never banned. RAM-only: a restart
// clears bans, same as the POC.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "common.h"

namespace m3 {

constexpr double kDwellS = 1200.0;     // 20 min presence before a ban
constexpr double kBanS = 3600.0;       // first ban length (1 h)
constexpr double kBanCapS = 14400.0;   // repeat-offender ceiling (4 h)

struct BanFired {
    std::string tail;
    double span_s;
    int offense;
};

class CirclingWatch {
public:
    explicit CirclingWatch(double dwell_s = kDwellS, double ttl = kBanS,
                           double cap = kBanCapS);

    // Accrue dwell for everyone in range; ban loiterers. Call once per
    // poll with the raw candidate list. Returns the bans that fired.
    std::vector<BanFired> update(const std::vector<Aircraft>& roster,
                                 double now_s);

    // Candidates still available for tracking.
    std::vector<Aircraft> allowed(const std::vector<Aircraft>& roster,
                                  double now_s) const;

    // census / diagnostics (the leak-census line on device)
    size_t dwell_n() const { return dwell_.size(); }
    size_t until_n() const { return until_.size(); }
    size_t strikes_n() const { return strikes_.size(); }
    int banned_count() const { return (int)until_.size(); }

private:
    double dwell_s_, ttl_, cap_;
    std::map<std::string, double> dwell_;    // hex -> first sighting
    std::map<std::string, double> until_;    // hex -> ban expiry
    std::map<std::string, int> strikes_;     // hex -> offense count
};

}  // namespace m3
