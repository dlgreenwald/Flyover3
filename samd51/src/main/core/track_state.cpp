// track_state.cpp — tl_track_data → FlightState adapter (pure logic).
//
// Sentinel rules (§8.4): absence is a sentinel, never zero. Unknown
// altitude is 0x7FFFFFFF (a real ground reading is 0); unknown speed
// 0xFFFF; unknown ETA 0xFFFF; unknown progress 0xFF. Empty strings
// mean unknown.
#include "track_state.h"

#include <cstdio>
#include <cstring>

#include "core/layout.h"
#include "core/state.h"
#include "core/typecache.h"

namespace m2 {

static std::string field(const char* p, size_t n) {
    // fixed-width char fields are NUL-padded, never NUL-guaranteed
    size_t len = 0;
    while (len < n && p[len] != 0) ++len;
    return strip(std::string(p, len));
}

// 3-letter airport label: IATA when exactly 3, else truncated ICAO
// (matrix2 state.cpp airport_label, verbatim).
static std::string airport_label(const char* iata, size_t iata_w,
                                 const char* icao, size_t icao_w) {
    std::string ia = upper(field(iata, iata_w));
    if (ia.size() == 3) return ia;
    std::string ic = upper(field(icao, icao_w));
    return ic.substr(0, 3);
}

std::string track_operator_code(const tl_track_data& td) {
    if (td.flags & TL_F_HAS_CARRIER) {
        std::string c = upper(field(td.carrier_icao, sizeof(td.carrier_icao)));
        if (!c.empty()) return c;
    }
    std::string cs = field(td.callsign, sizeof(td.callsign));
    std::string head = cs.substr(0, 3);
    if (head.empty()) return "";
    for (char c : head)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return "";
    return head;
}

std::string track_type_label(const tl_track_data& td) {
    std::string code = upper(field(td.type, sizeof(td.type)));
    if (code.empty()) return "";
    std::string label = typecache_get(code);  // drive tier → table tier
    if (!label.empty()) return label;
    return code;  // raw designator rendered as-is (no network tier)
}

static long pyround(double v) { return (long)std::nearbyint(v); }

static void add_item(FlightState* out, const char* buf) {
    if (out->data_n >= kDataItemsMax) return;
    set_str(out->data_items[out->data_n], kDataItemLen, buf);
    ++out->data_n;
}

// The cycling readout: ETE (route-confirmed ETA only), remaining,
// altitude, speed, range — whatever the record carries.
static void fill_data_items(FlightState* out, const tl_track_data& td) {
    bool confirmed = (td.flags & TL_F_ROUTE_PLAUSIBLE) != 0;
    if (confirmed && td.eta_min != TL_ETA_UNKNOWN) {
        long mm = td.eta_min;
        long hh = mm / 60;
        char buf[16];
        if (hh >= 10)
            snprintf(buf, sizeof(buf), "ETE %ldH", hh);
        else
            snprintf(buf, sizeof(buf), "ETE %ld:%02ld", hh, mm % 60);
        add_item(out, buf);
    }
    if (confirmed && td.remain_nm10 != 0xFFFFu && td.remain_nm10 != 0) {
        char buf[16];
        snprintf(buf, sizeof(buf), "REM %ld", pyround(td.remain_nm10 / 10.0));
        add_item(out, buf);
    }
    if (td.flags & TL_F_ON_GROUND) {
        add_item(out, "GND");
    } else if (td.alt_ft != TL_ALT_UNKNOWN) {
        char buf[16];
        double alt = (double)td.alt_ft;
        if (alt >= 10000.0)
            snprintf(buf, sizeof(buf), "FL%ld", pyround(alt / 100.0));
        else
            snprintf(buf, sizeof(buf), "ALT %ld", pyround(alt));
        add_item(out, buf);
    }
    char buf[16];
    if (td.gs_kt != TL_GS_UNKNOWN) {
        snprintf(buf, sizeof(buf), "GS %u", (unsigned)td.gs_kt);
        add_item(out, buf);
    }
    snprintf(buf, sizeof(buf), "RNG %ld", pyround(td.dist_nm10 / 10.0));
    add_item(out, buf);
}

void track_to_state(const tl_track_data& td, const TrackMeta& meta,
                    FlightState* out) {
    if (!out) return;
    out->clear();

    std::string tail = field(td.reg, sizeof(td.reg));
    if (tail.empty()) tail = field(td.callsign, sizeof(td.callsign));
    set_str(out->tail, sizeof(out->tail), tail);
    set_str(out->callsign, sizeof(out->callsign),
            field(td.callsign, sizeof(td.callsign)));

    // hex as display string (matrix2 kept it lowercase)
    char hexbuf[16];
    snprintf(hexbuf, sizeof(hexbuf), "%lx", (unsigned long)td.hex);
    set_str(out->hex, sizeof(out->hex), hexbuf);

    // the label tiers (drive → table → raw designator)
    // no type at all (the feed supplied neither t nor desc): display
    // the tail number rather than a blank line (user rule 2026-12-21)
    std::string type_label = track_type_label(td);
    if (type_label.empty())
        type_label = upper(strip(field(td.reg, sizeof(td.reg))));
    set_str(out->type, sizeof(out->type), type_label);

    // military branch: the recognition tables ride the reg + type code
    std::string tcode = upper(field(td.type, sizeof(td.type)));
    set_str(out->mil, sizeof(out->mil),
            mil_branch(tail, tcode));

    set_str(out->code, sizeof(out->code), track_operator_code(td));

    set_str(out->orig, sizeof(out->orig),
            airport_label(td.orig_iata, sizeof(td.orig_iata), td.orig_icao,
                          sizeof(td.orig_icao)));
    set_str(out->dest, sizeof(out->dest),
            airport_label(td.dest_iata, sizeof(td.dest_iata), td.dest_icao,
                          sizeof(td.dest_icao)));

    bool plausible = (td.flags & TL_F_ROUTE_PLAUSIBLE) != 0;
    out->pct = plausible && td.progress_pct != TL_PROGRESS_UNKNOWN
                   ? (double)td.progress_pct
                   : NaN;
    out->dist = td.dist_nm10 / 10.0;   // distance from home (matrix2 dst)
    // the query radius the ESP actually used (post-widening) rides in
    // the record (0 = an older/short record: fall back to settings —
    // note the fallback can label the query SHORT when widening ran)
    if (td.query_range_nm10 > 0)
        out->range = td.query_range_nm10 / 10.0;
    else
        out->range = isnum(meta.base_radius_nm) && meta.base_radius_nm > 0.0
                         ? meta.base_radius_nm
                         : NaN;
    out->landing = false;  // no rate data crosses the link
    out->on_ground = (td.flags & TL_F_ON_GROUND) != 0;
    out->source[0] = 0;

    fill_data_items(out, td);
}

}  // namespace m2
