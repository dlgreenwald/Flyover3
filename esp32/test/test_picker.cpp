// test_picker.cpp — pick + rarity + branch-and-bound + hysteresis
// (target.cpp) + circling bans.
#include "test_util.h"

#include <cstring>
#include <string>
#include <vector>

#include "circling.h"
#include "pick.h"
#include "target.h"

using namespace m3;

namespace {

Aircraft make(double dst, double alt, const char* hex, const char* type,
              const char* flight) {
    Aircraft a;
    a.clear();
    set_str(a.hex, sizeof(a.hex), hex);
    set_str(a.type, sizeof(a.type), type);
    set_str(a.flight, sizeof(a.flight), flight);
    a.dst = dst;
    a.alt = alt;
    a.gs = 400;
    a.seen_pos = 5;
    a.lat = 40;
    a.lon = -73;
    return a;
}

Airport apt(double lat, double lon) {
    Airport p;
    p.lat = lat;
    p.lon = lon;
    set_str(p.icao, sizeof(p.icao), "KAAA");
    return p;
}

}  // namespace

void test_all() {
    // 1) rarity tiers (the CODE+TIER blob pairs)
    CHECK_EQ_INT(rarity_index("B738"), 0);   // common types are absent from the blob
    CHECK_EQ_INT(rarity_index("C17"), 2);
    CHECK_EQ_INT(rarity_index("CONC"), 3);
    CHECK_EQ_INT(rarity_index("ZZZZ"), 0);
    CHECK_EQ_INT(rarity_index(""), 0);
    // watched identities
    CHECK(special_hit("adfdf9", "", ""));   // feed hex is lowercase
    CHECK(special_hit("", "92-9000", ""));
    CHECK(!special_hit("deadbe", "", ""));

    // 2) usable() gates: altitude floor, staleness, landing imminent
    Aircraft ok = make(10, 20000, "a00001", "B738", "DAL1");
    CHECK(usable(ok));
    Aircraft low = make(1, 50, "a00002", "C172", "N1");
    CHECK(!usable(low));                    // below 100 ft
    Aircraft stale = make(1, 20000, "a00003", "B738", "DAL2");
    stale.seen_pos = 400;
    CHECK(!usable(stale));                  // over 300 s
    Aircraft landing = make(1, 300, "a00004", "B738", "DAL3");
    landing.baro_rate = -3000;              // seconds-to-ground < 120
    CHECK(!usable(landing));

    // 3) ranked(): best-cheap-first, stable, cut to the shortlist
    {
        std::vector<Aircraft> c;
        c.push_back(make(40, 30000, "a00001", "C172", "N111"));
        c.push_back(make(5, 5000, "a00002", "C172", "N112"));
        c.push_back(make(10, 8000, "a00003", "CONC", "BAW1"));
        c.push_back(make(3, 100, "a00004", "C172", "N113"));  // unusable
        auto r = ranked(c, 50.0, 2);
        CHECK_EQ_INT(r.size(), 2);
        CHECK_STREQ(r[0].hex, "a00003");    // rarity beats proximity here?
        // N112: prox (1-5/50)=0.9, low (1-5000/35000)=0.857 -> 2*0.9+0.857
        // N111: prox 0.2, low 0.143 -> 0.543
        CHECK_STREQ(r[1].hex, "a00002");
    }

    // 4) branch-and-bound: the bound cuts candidates that cannot win
    {
        std::vector<Aircraft> c;
        c.push_back(make(1, 2000, "a00001", "C172", "N111"));  // huge
        c.push_back(make(45, 34000, "a00002", "C172", "N112"));
        RoutePicker p(c, 50.0, "US");
        // route-less walk: the first candidate wins; the bound ends it
        int visited = 0;
        while (p.next_candidate()) {
            p.visit(*p.next_candidate(), nullptr);
            ++visited;
            if (visited > 4) break;
        }
        CHECK_EQ_INT(visited, 1);
        CHECK(p.winner() != nullptr);
        CHECK_STREQ(p.winner()->hex, "a00001");
    }

    // 5) hysteresis: never switch while the current target is visible
    {
        // r[1] is the current target; r[0] outranks it but is not
        // 20 % closer
        std::vector<Aircraft> r;
        r.push_back(make(9, 10000, "a00002", "C172", "N112"));
        r.push_back(make(10, 20000, "a00001", "C172", "N111"));  // cur
        uint32_t cur = ac_hex_id(r[1]);
        CHECK_EQ_INT(pick_target(r, cur, 10.0, ""), 1);          // keep
        // a challenger 20 % closer wins
        r[0].dst = 7.0;
        CHECK_EQ_INT(pick_target(r, cur, 10.0, ""), 0);
        // once the current target leaves the roster, the best wins
        std::vector<Aircraft> r2;
        r2.push_back(make(20, 20000, "a00002", "C172", "N112"));
        CHECK_EQ_INT(pick_target(r2, cur, 10.0, ""), 0);
        // empty sky
        std::vector<Aircraft> none;
        CHECK_EQ_INT(pick_target(none, 0, NaN, ""), -1);
        // watch_cs overrides rank
        std::vector<Aircraft> r3;
        r3.push_back(make(2, 5000, "a00001", "C172", "UAL1"));
        r3.push_back(make(30, 30000, "a00002", "C172", "DAL4"));
        CHECK_EQ_INT(pick_target(r3, 0, NaN, "DAL4"), 1);
        CHECK_EQ_INT(pick_target(r3, 0, NaN, "DAL9"), 0);  // absent: best
    }

    // 6) circling bans: dwell + escalation, landing never banned
    {
        CirclingWatch w(10.0, 60.0, 120.0);
        std::vector<Aircraft> roster;
        roster.push_back(make(2, 1000, "a00001", "C172", "N111"));
        auto f0 = w.update(roster, 0.0);
        CHECK_EQ_INT(f0.size(), 0);
        auto f1 = w.update(roster, 11.0);      // dwell exceeded
        CHECK_EQ_INT(f1.size(), 1);
        auto f2 = w.update(roster, 12.0);      // still banned, no re-fire
        CHECK_EQ_INT(f2.size(), 0);
        // gone from the area: the clock resets
        std::vector<Aircraft> gone;
        gone.push_back(make(2, 1000, "a00009", "C172", "N999"));
        w.update(gone, 70.0);
        auto f3 = w.update(roster, 71.0);
        CHECK_EQ_INT(f3.size(), 0);            // leaving reset the clock
        auto f4 = w.update(roster, 81.0);      // full dwell again: #2
        CHECK_EQ_INT(f4.size(), 1);
        CHECK_NEAR(f4[0].span_s, 120.0, 1e-9); // offense #2: doubled ttl
        // landing approach never banned
        std::vector<Aircraft> land;
        Aircraft la = make(2, 300, "a00008", "C172", "N888");
        la.baro_rate = -3000;
        land.push_back(la);
        for (double t = 0.0; t <= 40.0; t += 5.0)
            CHECK_EQ_INT(w.update(land, t).size(), 0);
    }
}

TEST_MAIN
