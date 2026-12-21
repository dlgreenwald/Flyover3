// pick.cpp — port of matrix/pick.py: candidate filtering + interest
// score + the branch-and-bound RoutePicker (one candidate per step).
#include "pick.h"

#include <algorithm>
#include <utility>

#include "layout.h"

namespace m3 {

// Python _alt: "ground" -> 0, else the numeric alt; NaN absent.
double ac_alt(const Aircraft& ac) {
    if (ac.ground) return 0.0;
    return ac.alt;
}

// baro_rate else geom_rate.
double ac_rate(const Aircraft& ac) {
    if (isnum(ac.baro_rate)) return ac.baro_rate;
    return ac.geom_rate;
}

std::string ac_callsign(const Aircraft& ac) {
    return strip(str_of(ac.flight));
}

// Airborne, fresh, not on the ground, not about to land.
bool usable(const Aircraft& ac) {
    double alt = ac_alt(ac);
    if (!isnum(alt) || alt <= 100.0) return false;
    double gs = ac.gs;
    double rate = ac_rate(ac);
    double seen = ac.seen_pos;
    if (isnum(seen) && seen > kStaleS) return false;
    if (landing_imminent(alt, gs, rate)) return false;
    return true;
}

// Proximity + altitude + rarity, no route needed (the dst comes with
// the feed). The special-hit (the watched tail) = the top tier
// regardless of distance.
double cheap_score(const Aircraft& ac, double radius) {
    double dist = isnum(ac.dst) ? ac.dst : 0.0;
    double prox = radius > 0 ? std::max(0.0, 1.0 - dist / radius) : 0.0;
    double alt = ac_alt(ac);
    double low = isnum(alt) ? std::max(0.0, 1.0 - alt / kAltCeilingFt) : 0.0;
    double score = kProxWeight * prox + kAltWeight * low;
    std::string t = upper(strip(str_of(ac.type)));
    if (!t.empty()) {
        int tier = rarity_index(t);
        if (tier) score += kRarityWeight * tier;
    }
    if (special_hit(str_of(ac.hex), str_of(ac.reg),
                    strip(str_of(ac.flight))))
        score += kRarityWeight * 4;  // the watched tail: the top tier
    return score;
}

// Route component: +ROUTE_WEIGHT confirmed, penalty when gate fails.
double route_score(const Aircraft& ac, const Route* route, double tolerance) {
    if (!route) return 0.0;
    RoutePct rp = pct_of_route(ac.lat, ac.lon, &route->origin,
                               &route->destination, tolerance);
    return rp.confirmed ? kRouteWeight : kRouteFailPenalty;
}

// 1.0 when an endpoint lies outside the observer's country.
double intl_score(const Route* route, const std::string& observer_country) {
    if (!route || observer_country.empty()) return 0.0;
    std::string obs = upper(strip(observer_country));
    std::string oc = upper(strip(str_of(route->origin.country)));
    std::string dc = upper(strip(str_of(route->destination.country)));
    if (obs.empty() || oc.empty() || dc.empty()) return 0.0;
    return (oc != obs || dc != obs) ? 1.0 : 0.0;
}

double interest(const Aircraft& ac, const Route* route, double radius,
                const std::string& observer_country, double tolerance) {
    double total = cheap_score(ac, radius);
    double rs = route_score(ac, route, tolerance);
    total += rs;
    if (route && rs > 0)
        total += kIntlWeight * intl_score(route, observer_country);
    return total;
}

// Usable candidates, best-cheap-first (stable, as Python's sort), cut
// to the route shortlist.
std::vector<Aircraft> ranked(const std::vector<Aircraft>& candidates,
                             double radius, int shortlist) {
    std::vector<std::pair<double, const Aircraft*>> scored;
    scored.reserve(candidates.size());
    for (const Aircraft& ac : candidates)
        if (usable(ac)) scored.emplace_back(cheap_score(ac, radius), &ac);
    std::stable_sort(scored.begin(), scored.end(),
                     [](const std::pair<double, const Aircraft*>& a,
                        const std::pair<double, const Aircraft*>& b) {
                         return a.first > b.first;  // stable for ties
                     });
    std::vector<Aircraft> live;
    live.reserve(scored.size());
    for (auto& s : scored) live.push_back(*s.second);
    size_t cap = (size_t)std::max(1, shortlist);
    if (live.size() > cap) live.resize(cap);
    return live;
}

// Upper bound on interest for a candidate: cheap + route + intl.
double max_possible_score(const Aircraft& ac, double radius) {
    return cheap_score(ac, radius) + kRouteWeight + kIntlWeight;
}

RoutePicker::RoutePicker(const std::vector<Aircraft>& candidates,
                         double radius, const std::string& observer_country,
                         double tolerance)
    : short_(ranked(candidates, radius)),
      radius_(radius),
      country_(observer_country),
      tolerance_(tolerance) {}

// Next candidate that may still win, with the branch-and-bound check
// applied BEFORE its (possibly expensive) route lookup, or nullptr
// when the walk is over.
const Aircraft* RoutePicker::next_candidate() {
    while (i_ < (int)short_.size()) {
        const Aircraft& ac = short_[i_];
        if (winner_seen_ && max_possible_score(ac, radius_) <= best_score_) {
            i_ = (int)short_.size();  // nothing remaining can win
            return nullptr;
        }
        return &ac;
    }
    return nullptr;
}

// Score one candidate with its (possibly null) route; advance the walk.
void RoutePicker::visit(const Aircraft& ac, const Route* route) {
    // The winner is the SHORTLIST SLOT (Python: self.winner = ac where
    // ac = self._short[self._i]) — never the caller's argument, which
    // may be a reused buffer member (the poller's candidate_).
    const Aircraft* slot = i_ < (int)short_.size() ? &short_[i_] : &ac;
    double score =
        interest(ac, route, radius_, country_, tolerance_);
    if (!winner_seen_ || score > best_score_) {
        best_score_ = score;
        winner_ = slot;
        winner_seen_ = true;
        if (route) {
            best_route_store_ = *route;
            best_route_ = &best_route_store_;
        } else {
            best_route_store_ = Route{};
            best_route_ = nullptr;
        }
    }
    ++i_;
}

// Blocking form of the walk (matrix/pick.py step()): the bound check,
// then score-and-advance. NOTE: pick.h declares no resolve callback, so
// the blocking form scores with a null route; the caller resolves routes
// itself through next_candidate()/visit().
bool RoutePicker::step() {
    while (i_ < (int)short_.size()) {
        const Aircraft& ac = short_[i_];
        ++i_;
        if (winner_seen_ && max_possible_score(ac, radius_) <= best_score_) {
            i_ = (int)short_.size();  // nothing remaining can win
            return false;
        }
        double score = interest(ac, nullptr, radius_, country_, tolerance_);
        if (!winner_seen_ || score > best_score_) {
            best_score_ = score;
            winner_ = &ac;
            winner_seen_ = true;
            best_route_store_ = Route{};
            best_route_ = nullptr;
        }
        return true;
    }
    return false;
}

}  // namespace m3
