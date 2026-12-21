// pick.h — port of matrix/pick.py: candidate filtering + interest score
// + the branch-and-bound RoutePicker (one candidate per step).
#pragma once

#include <vector>

#include "common.h"
#include "rarity.h"

namespace m3 {

// Python _alt: "ground" -> 0, else the numeric alt; NaN absent.
double ac_alt(const Aircraft& ac);
double ac_rate(const Aircraft& ac);      // baro_rate else geom_rate
std::string ac_callsign(const Aircraft& ac);

// Airborne, fresh, not on the ground, not about to land.
bool usable(const Aircraft& ac);

// Proximity + altitude + rarity (the stream-time cheap score).
double cheap_score(const Aircraft& ac, double radius);

// +ROUTE_WEIGHT confirmed, ROUTE_FAIL_PENALTY when the gate fails.
double route_score(const Aircraft& ac, const Route* route,
                   double tolerance = kDetourTolerance);

// 1.0 when an endpoint lies outside the observer's country.
double intl_score(const Route* route, const std::string& observer_country);

double interest(const Aircraft& ac, const Route* route, double radius,
                const std::string& observer_country = "",
                double tolerance = kDetourTolerance);

// Usable candidates, best-cheap-first, cut to the shortlist.
std::vector<Aircraft> ranked(const std::vector<Aircraft>& candidates,
                             double radius, int shortlist = kShortlist);

double max_possible_score(const Aircraft& ac, double radius);

class RoutePicker {
public:
    RoutePicker() = default;             // poller holds it by value;
                                         // assigned at stream completion
    RoutePicker(const std::vector<Aircraft>& candidates, double radius,
                const std::string& observer_country = "",
                double tolerance = kDetourTolerance);

    // Next candidate that may still win (branch-and-bound BEFORE its
    // possibly expensive route lookup), or nullptr when done.
    const Aircraft* next_candidate();

    // Score one candidate with its (possibly null) route; advance.
    void visit(const Aircraft& ac, const Route* route);

    // Blocking form of the walk (matrix/pick.py step()): the bound
    // check, then score-with-null-route and advance; True while more
    // candidates remain that could still win.
    bool step();

    void spend_time(double s) { spent_ += s; }
    void set_time_budget(double s) { time_budget_ = s; }
    bool budget_exhausted() const {
        return time_budget_ >= 0 && spent_ >= time_budget_;
    }

    const Aircraft* winner() const { return winner_; }
    const Route* best_route() const { return best_route_; }
    double best_score() const { return best_score_; }
    int remaining() const { return (int)short_.size() - i_; }
    int index() const { return i_; }
    void set_index(int i) { i_ = i; }
    bool has_winner() const { return winner_seen_; }

private:
    std::vector<Aircraft> short_;
    double radius_ = 0.0;
    std::string country_;
    double tolerance_ = kDetourTolerance;
    int i_ = 0;
    double spent_ = 0.0;
    double time_budget_ = -1.0;          // <0: unlimited (host path)
    const Aircraft* winner_ = nullptr;
    Route best_route_store_{};           // storage: the winner's route
    const Route* best_route_ = nullptr;
    double best_score_ = 0.0;
    bool winner_seen_ = false;
};

}  // namespace m3
