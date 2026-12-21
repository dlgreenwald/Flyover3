// test/test_track_state.cpp — the tl_track_data -> FlightState adapter
// (sentinels per §8.4, the three type-label tiers, the operator code).
#include "test_util.h"

#include <string.h>

#include "tb_link/link.h"
#include "core/track_state.h"

using namespace m2;

static tl_track_data make_trk() {
    tl_track_data td;
    memset(&td, 0, sizeof(td));
    td.state = TL_ST_TRACKING;
    td.seq = 7;
    td.hex = 0xA12345u;
    strcpy(td.callsign, "DAL1234");
    strcpy(td.reg, "N12345");
    strcpy(td.type, "B738");
    strcpy(td.orig_icao, "KSEA");
    strcpy(td.orig_iata, "SEA");
    strcpy(td.dest_icao, "KDCA");
    strcpy(td.dest_iata, "DCA");
    td.alt_ft = 33000;
    td.gs_kt = 430;
    td.dist_nm10 = 123;
    td.remain_nm10 = 4560;
    td.eta_min = 95;
    td.progress_pct = 62;
    td.flags = TL_F_ROUTE_KNOWN | TL_F_ROUTE_PLAUSIBLE | TL_F_HAS_REG |
               TL_F_HAS_CARRIER;
    strcpy(td.carrier_icao, "DAL");
    strcpy(td.carrier_name, "Delta");
    return td;
}

int main() {
    // a routed carrier flight
    TrackMeta meta;
    meta.base_radius_nm = 10.0;
    tl_track_data td = make_trk();
    FlightState fs;
    track_to_state(td, meta, &fs);
    CHECK_STR(fs.callsign, "DAL1234");
    CHECK_STR(fs.tail, "N12345");
    CHECK_STR(fs.code, "DAL");        // HAS_CARRIER -> carrier_icao
    CHECK_STR(fs.orig, "SEA");        // IATA wins when exactly 3
    CHECK_STR(fs.dest, "DCA");
    CHECK(fs.pct == 62.0);
    CHECK(fs.dist == 12.3);
    CHECK(fs.range == 10.0);
    CHECK(!fs.on_ground);
    CHECK(fs.data_n >= 3);
    bool has_ete = false, has_alt = false, has_rng = false, has_rem = false;
    for (int i = 0; i < fs.data_n; ++i) {
        if (strncmp(fs.data_items[i], "ETE", 3) == 0) has_ete = true;
        if (strncmp(fs.data_items[i], "FL", 2) == 0) has_alt = true;  // FL330
        if (strncmp(fs.data_items[i], "RNG", 3) == 0) has_rng = true;
        if (strncmp(fs.data_items[i], "REM", 3) == 0) has_rem = true;
    }
    CHECK(has_ete && has_alt && has_rng && has_rem);
    CHECK_STR(fs.data_items[0], "ETE 1:35");

    // the label tiers: drive override -> generated table -> raw code.
    // (No provider installed in this test: the compiled-in generated
    // table answers, the raw designator is the last tier.)
    std::string label = track_type_label(td);
    CHECK(!label.empty());
    // B738 is in the shipped generated table (737 family)
    CHECK(label.find("737") != std::string::npos);

    // unknown code: raw designator rendered as-is
    tl_track_data td2 = make_trk();
    strcpy(td2.type, "ZZZ9");
    label = track_type_label(td2);
    CHECK_STR(label.c_str(), "ZZZ9");

    // empty code: no lookup, the sentinel renders
    tl_track_data td3 = make_trk();
    td3.type[0] = 0;
    label = track_type_label(td3);
    CHECK(label.empty());

    // sentinels: unknown altitude/speed/ETA never render as zero
    tl_track_data td4 = make_trk();
    td4.alt_ft = TL_ALT_UNKNOWN;
    td4.gs_kt = 250;                  // a real speed still shows
    td4.eta_min = TL_ETA_UNKNOWN;
    td4.progress_pct = TL_PROGRESS_UNKNOWN;
    td4.remain_nm10 = 0xFFFF;
    td4.flags = TL_F_HAS_REG;   // no route, no carrier
    td4.carrier_icao[0] = 0;
    track_to_state(td4, meta, &fs);
    CHECK(fs.orig[0] != 0);            // route labels still show
    CHECK(fs.pct != fs.pct);           // NaN: progress bar hidden
    has_ete = has_alt = has_rng = has_rem = false;
    bool has_gs = false;
    for (int i = 0; i < fs.data_n; ++i) {
        if (strncmp(fs.data_items[i], "ETE", 3) == 0) has_ete = true;
        if (strncmp(fs.data_items[i], "FL", 2) == 0) has_alt = true;
        if (strncmp(fs.data_items[i], "GS", 2) == 0) has_gs = true;
        if (strncmp(fs.data_items[i], "REM", 3) == 0) has_rem = true;
    }
    CHECK(!has_ete && !has_rem);
    CHECK(has_gs);                     // a real GS still shows
    (void)has_alt;
    (void)has_rng;

    // on ground: a real 0 altitude is a ground reading, GND item
    tl_track_data td5 = make_trk();
    td5.alt_ft = 0;
    td5.flags = TL_F_ON_GROUND;
    track_to_state(td5, meta, &fs);
    CHECK(fs.on_ground);
    has_alt = false;
    for (int i = 0; i < fs.data_n; ++i)
        if (strcmp(fs.data_items[i], "GND") == 0) has_alt = true;
    CHECK(has_alt);

    // operator code fallback: 3-letter alphabetic callsign head
    tl_track_data td6 = make_trk();
    td6.flags = TL_F_HAS_CARRIER;
    td6.carrier_icao[0] = 0;          // carrier flag but empty ICAO
    strcpy(td6.carrier_name, "Generic");
    CHECK_STR(track_operator_code(td6).c_str(), "DAL");  // callsign head
    tl_track_data td7 = make_trk();
    td7.flags = 0;
    CHECK_STR(track_operator_code(td7).c_str(), "DAL");

    // military branch from the reg format (USAF FY-NNNN tail)
    tl_track_data td8 = make_trk();
    strcpy(td8.reg, "82-1234");
    strcpy(td8.type, "C17");
    td8.callsign[0] = 0;
    td8.flags = TL_F_HAS_REG;
    track_to_state(td8, meta, &fs);
    CHECK_STR(fs.mil, "USAF");

    return report("test_track_state");
}
