// test_compose.cpp — TRACK_DATA composition (SPEC §8.4): sentinels,
// flags, seq semantics, carrier, progress/ETA math.
#include "test_util.h"

#include <cstring>

#include "compose.h"
#include "target.h"

using namespace m3;

// the 160-byte layout (type_label removed, steering 2026-12-20);
// tolerates the pre-removal 180 B header while matrix3/common lands
static_assert(sizeof(tl_track_data) == 160 || sizeof(tl_track_data) == 180,
              "tl_track_data must be the 160-byte record (or 180 B "
              "until the tb_link removal lands)");

namespace {

Aircraft ac() {
    Aircraft a;
    a.clear();
    set_str(a.hex, sizeof(a.hex), "a1b2c3");
    set_str(a.flight, sizeof(a.flight), "DAL1234");
    set_str(a.reg, sizeof(a.reg), "N777DK");
    set_str(a.type, sizeof(a.type), "B738");
    a.lat = 40.5;
    a.lon = -73.9;
    a.alt = 28000;
    a.gs = 420;
    a.dst = 20.0;
    a.seen_pos = 30;
    return a;
}

Airport apt(double lat, double lon, const char* icao, const char* iata) {
    Airport p;
    p.lat = lat;
    p.lon = lon;
    set_str(p.icao, sizeof(p.icao), icao);
    set_str(p.iata, sizeof(p.iata), iata);
    return p;
}

}  // namespace

void test_all() {
    // 1) full record: TRACKING with a gate-confirmed route
    {
        Aircraft a = ac();
        Route r;
        r.origin = apt(41.0, -73.0, "KJFK", "JFK");
        r.destination = apt(51.4, -0.4, "EGLL", "LHR");
        set_str(r.airline, sizeof(r.airline), "DAL");
        set_str(r.source, sizeof(r.source), "adsbdb");
        r.valid = true;

        ComposeInputs in;
        in.state = TL_ST_TRACKING;
        in.seq = 7;
        in.ac = &a;
        in.route = &r;
        in.obs_lat = 40.0;
        in.obs_lon = -73.0;
        in.now_epoch = 1000;
        in.last_fetch_epoch = 1000;
        in.quota_rem = 123;
        in.poll_next_s = 55;
        in.http_code = 0;

        tl_track_data d;
        compose_track(in, &d);
        CHECK_EQ_INT(d.state, TL_ST_TRACKING);
        CHECK_EQ_INT(d.seq, 7);
        CHECK_EQ_INT(d.hex, 0xa1b2c3);
        CHECK_STREQ(d.callsign, "DAL1234");
        CHECK_STREQ(d.reg, "N777DK");
        CHECK_STREQ(d.type, "B738");
        CHECK_STREQ(d.orig_icao, "KJFK");
        CHECK_STREQ(d.orig_iata, "JFK");
        CHECK_STREQ(d.dest_icao, "EGLL");
        CHECK_STREQ(d.dest_iata, "LHR");
        CHECK_EQ_INT(d.alt_ft, 28000);
        CHECK_EQ_INT(d.gs_kt, 420);
        CHECK_EQ_INT(d.dist_nm10, 200);
        CHECK_EQ_INT(d.quota_rem, 123);
        CHECK_EQ_INT(d.poll_next_s, 55);
        CHECK_EQ_INT(d.age_s, 30);
        CHECK_EQ_INT(d.fetch_age_s, 0);
        CHECK(d.flags & TL_F_ROUTE_KNOWN);
        CHECK(d.flags & TL_F_ROUTE_PLAUSIBLE);
        CHECK(d.flags & TL_F_HAS_TYPE);
        CHECK(d.flags & TL_F_HAS_REG);
        CHECK(d.flags & TL_F_HAS_CARRIER);
        CHECK_STREQ(d.carrier_icao, "DAL");
        CHECK_EQ_INT(d.carrier_src, TL_CSRC_ADSBDB);
        // progress: JFK->LHR, aircraft 20 nm from JFK = ~0 %
        CHECK(d.progress_pct != TL_PROGRESS_UNKNOWN);
        CHECK(d.progress_pct < 5);
        CHECK(d.remain_nm10 > 29000);
        CHECK(d.eta_min != TL_ETA_UNKNOWN);
        CHECK(d.eta_min > 100);
        CHECK(d.lat_e5 == 4050000);
        CHECK(d.lon_e5 == -7390000);
        // bearing: aircraft NNE of the observer
        CHECK(d.brg_deg > 290 && d.brg_deg < 320);   // NNW of the observer
    }

    // 2) sentinels, never zero-absence
    {
        Aircraft a = ac();
        a.alt = NaN;
        a.gs = NaN;
        a.dst = NaN;
        a.seen_pos = NaN;
        set_str(a.type, sizeof(a.type), "");
        ComposeInputs in;
        in.state = TL_ST_TRACKING;
        in.seq = 3;
        in.ac = &a;
        in.now_epoch = 1000;
        tl_track_data d;
        compose_track(in, &d);
        CHECK_EQ_INT(d.alt_ft, TL_ALT_UNKNOWN);
        CHECK_EQ_INT(d.gs_kt, TL_GS_UNKNOWN);
        CHECK_EQ_INT(d.eta_min, TL_ETA_UNKNOWN);
        CHECK_EQ_INT(d.progress_pct, TL_PROGRESS_UNKNOWN);
        CHECK_EQ_INT(d.age_s, 0);
        CHECK(!(d.flags & TL_F_HAS_TYPE));
        CHECK(!(d.flags & TL_F_ROUTE_KNOWN));
    }

    // 3) on-ground: alt 0 is a REAL reading + ON_GROUND flag
    {
        Aircraft a = ac();
        a.alt = NaN;
        a.ground = true;
        ComposeInputs in;
        in.ac = &a;
        in.now_epoch = 1000;
        tl_track_data d;
        compose_track(in, &d);
        CHECK_EQ_INT(d.alt_ft, 0);
        CHECK(d.flags & TL_F_ON_GROUND);
    }

    // 4) no target: telemetry rides, identity empty, sentinels set
    {
        ComposeInputs in;
        in.state = TL_ST_NONE;
        in.seq = 9;
        in.now_epoch = 1000;
        in.last_fetch_epoch = 940;
        tl_track_data d;
        compose_track(in, &d);
        CHECK_EQ_INT(d.seq, 9);
        CHECK_EQ_INT(d.hex, 0);
        CHECK_EQ_INT(d.alt_ft, TL_ALT_UNKNOWN);
        CHECK_EQ_INT(d.gs_kt, TL_GS_UNKNOWN);
        CHECK_EQ_INT(d.fetch_age_s, 60);
    }

    // 5) NO_ROUTE: gate-failing route keeps ROUTE_KNOWN, not PLAUSIBLE
    {
        Aircraft a = ac();
        Route r;
        r.origin = apt(0.0, 0.0, "KAAA", "");
        r.destination = apt(0.5, 0.5, "KBBB", "");
        set_str(r.source, sizeof(r.source), "standing");
        set_str(r.airline, sizeof(r.airline), "SWA");
        r.valid = true;   // aircraft far off the great circle
        ComposeInputs in;
        in.state = TL_ST_NO_ROUTE;
        in.ac = &a;
        in.route = &r;
        in.now_epoch = 1000;
        tl_track_data d;
        compose_track(in, &d);
        CHECK_EQ_INT(d.state, TL_ST_NO_ROUTE);
        CHECK(d.flags & TL_F_ROUTE_KNOWN);
        CHECK(!(d.flags & TL_F_ROUTE_PLAUSIBLE));
        CHECK_EQ_INT(d.progress_pct, TL_PROGRESS_UNKNOWN);
        CHECK_STREQ(d.carrier_icao, "SWA");
        CHECK_EQ_INT(d.carrier_src, TL_CSRC_STANDING);
    }

    // 6) type: roster `t` wins; else the 2-4 char alphanumeric desc
    {
        Aircraft a = ac();
        set_str(a.type, sizeof(a.type), "");
        set_str(a.desc, sizeof(a.desc), "BOEING 737");
        ComposeInputs in;
        in.ac = &a;
        tl_track_data d;
        compose_track(in, &d);
        CHECK_STREQ(d.type, "");     // long desc is not a designator
        set_str(a.desc, sizeof(a.desc), "BCS3");
        compose_track(in, &d);
        CHECK_STREQ(d.type, "BCS3");
        set_str(a.type, sizeof(a.type), "b738");   // case-normalized
        compose_track(in, &d);
        CHECK_STREQ(d.type, "B738");
    }

    // 7) seq rule helper
    CHECK(target_changed(1, 1) == false);
    CHECK(target_changed(1, 2) == true);
}

TEST_MAIN
