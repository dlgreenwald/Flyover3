// compose.cpp — pure TRACK_DATA (0xA0) composition, SPEC §8.4.
// Port of matrix2's state.from_closest field discipline, retargeted to
// the tl_track_data wire record with spec sentinels.
#include "compose.h"

#include <cmath>

#include "layout.h"
#include "target.h"

namespace m3 {

std::string track_type_of(const Aircraft& ac) {
    std::string t = upper(strip(str_of(ac.type)));
    if (!t.empty() && t.size() <= 4) {
        bool ok = true;
        for (char c : t)
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')))
                ok = false;
        if (ok) return t;
    }
    // fallback: the normalized 2–4 char alphanumeric `desc`
    std::string d = upper(strip(str_of(ac.desc)));
    if (d.size() >= 2 && d.size() <= 4) {
        bool ok = true;
        for (char c : d)
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')))
                ok = false;
        if (ok) return d;
    }
    return "";
}

double bearing_deg(double obs_lat, double obs_lon, double ac_lat,
                   double ac_lon) {
    if (!isnum(obs_lat) || !isnum(obs_lon) || !isnum(ac_lat) ||
        !isnum(ac_lon))
        return NaN;
    double p1 = obs_lat * 3.14159265358979323846 / 180.0;
    double p2 = ac_lat * 3.14159265358979323846 / 180.0;
    double dl = (ac_lon - obs_lon) * 3.14159265358979323846 / 180.0;
    double y = std::sin(dl) * std::cos(p2);
    double x = std::cos(p1) * std::sin(p2) -
               std::sin(p1) * std::cos(p2) * std::cos(dl);
    double brg = std::atan2(y, x) * 180.0 / 3.14159265358979323846;
    if (brg < 0.0) brg += 360.0;
    return brg;
}

static void put_str(char* dst, size_t cap, const std::string& v) {
    set_str(dst, cap, v);
}

static uint16_t clamp_u16(double v) {
    if (!isnum(v)) return 0;
    if (v < 0.0) return 0;
    if (v > 65535.0) return 65535;
    return (uint16_t)std::lround(v);
}

void compose_track(const ComposeInputs& in, tl_track_data* out) {
    if (!out) return;
    *out = tl_track_data{};                    // zeroed: sentinels below
    out->state = in.state;
    out->seq = in.seq;
    out->quota_rem = in.quota_rem;
    out->poll_next_s = in.poll_next_s;
    out->http_code = in.http_code;
    out->rssi = in.rssi;
    out->query_range_nm10 = in.query_range_nm10;

    const Aircraft* ac = in.ac;
    if (!ac) {
        // no target: identity fields stay empty; telemetry still rides
        out->alt_ft = TL_ALT_UNKNOWN;
        out->gs_kt = TL_GS_UNKNOWN;
        out->progress_pct = TL_PROGRESS_UNKNOWN;
        out->eta_min = TL_ETA_UNKNOWN;
        if (isnum(in.last_fetch_epoch)) {
            double a = in.now_epoch - in.last_fetch_epoch;
            if (a < 0) a = 0;
            out->fetch_age_s = clamp_u16(a);
        }
        return;
    }

    // identity
    out->hex = ac_hex_id(*ac);
    put_str(out->callsign, sizeof(out->callsign), strip(str_of(ac->flight)));
    put_str(out->reg, sizeof(out->reg), strip(str_of(ac->reg)));
    put_str(out->type, sizeof(out->type), track_type_of(*ac));

    // route + carrier
    const Route* route = (in.route && in.route->valid) ? in.route : nullptr;
    if (route) {
        put_str(out->orig_icao, sizeof(out->orig_icao),
                upper(strip(str_of(route->origin.icao))));
        put_str(out->orig_iata, sizeof(out->orig_iata),
                upper(strip(str_of(route->origin.iata))));
        put_str(out->dest_icao, sizeof(out->dest_icao),
                upper(strip(str_of(route->destination.icao))));
        put_str(out->dest_iata, sizeof(out->dest_iata),
                upper(strip(str_of(route->destination.iata))));
        std::string al = upper(strip(str_of(route->airline)));
        put_str(out->carrier_icao, sizeof(out->carrier_icao),
                al.size() > 4 ? al.substr(0, 4) : al);
        out->carrier_src =
            std::string(route->source) == "adsbdb"   ? TL_CSRC_ADSBDB
            : std::string(route->source) == "standing" ? TL_CSRC_STANDING
                                                       : TL_CSRC_NONE;
    }
    // HAS_CARRIER = non-empty name OR ICAO (§8.4); carrier_iata/name
    // stay empty until a name source exists (D12).
    if (out->carrier_icao[0]) out->flags |= TL_F_HAS_CARRIER;

    // position / motion (absence is a sentinel)
    if (ac->ground)
        out->alt_ft = 0;                   // 0 is a REAL reading
    else if (isnum(ac->alt))
        out->alt_ft = (int32_t)std::lround(ac->alt);
    else
        out->alt_ft = TL_ALT_UNKNOWN;
    out->gs_kt = isnum(ac->gs) ? clamp_u16(ac->gs) : TL_GS_UNKNOWN;
    // the roster whitelist carries no heading field: track_deg10 stays
    // 0 (unknown is not representable in this field — documented)
    out->track_deg10 = 0;
    out->dist_nm10 = isnum(ac->dst) ? clamp_u16(ac->dst * 10.0) : 0;
    {
        double brg = bearing_deg(in.obs_lat, in.obs_lon, ac->lat, ac->lon);
        out->brg_deg =
            isnum(brg) ? (uint16_t)(((int)std::lround(brg)) % 360) : 0;
    }

    // route progress / remaining / ETA (gate-confirmed only)
    RoutePct rp = pct_of_route(ac->lat, ac->lon,
                               route ? &route->origin : nullptr,
                               route ? &route->destination : nullptr,
                               kDetourTolerance);
    if (rp.confirmed) {
        out->flags |= TL_F_ROUTE_KNOWN | TL_F_ROUTE_PLAUSIBLE;
        out->progress_pct = (uint8_t)(rp.pct < 0.0 ? 0
                                       : (rp.pct > 100.0 ? 100
                                                          : std::lround(rp.pct)));
        double d_rem = haversine_nm(ac->lat, ac->lon,
                                    route->destination.lat,
                                    route->destination.lon);
        out->remain_nm10 = clamp_u16(d_rem * 10.0);
        if (isnum(ac->gs) && ac->gs > 60.0)
            out->eta_min = clamp_u16(d_rem / ac->gs * 60.0);
        else
            out->eta_min = TL_ETA_UNKNOWN;
    } else {
        if (route) out->flags |= TL_F_ROUTE_KNOWN;  // known, gate failed
        out->progress_pct = TL_PROGRESS_UNKNOWN;
        out->eta_min = TL_ETA_UNKNOWN;
    }

    // lat/lon (always valid for a winner — from_closest's gate; 0/0
    // only for the degenerate no-position case, which callers never
    // construct)
    if (isnum(ac->lat) && isnum(ac->lon)) {
        out->lat_e5 = (int32_t)std::lround(ac->lat * 100000.0);
        out->lon_e5 = (int32_t)std::lround(ac->lon * 100000.0);
    }

    // ages
    if (isnum(ac->seen_pos)) {
        double age = ac->seen_pos;
        if (age < 0) age = 0;
        out->age_s = clamp_u16(age);
    }
    if (isnum(in.last_fetch_epoch)) {
        double a = in.now_epoch - in.last_fetch_epoch;
        if (a < 0) a = 0;
        out->fetch_age_s = clamp_u16(a);
    }

    // flags
    if (ac->ground) out->flags |= TL_F_ON_GROUND;
    if (!out->type[0]) {
        // HAS_TYPE stays clear
    } else {
        out->flags |= TL_F_HAS_TYPE;
    }
    if (out->reg[0]) out->flags |= TL_F_HAS_REG;
    // EMERGENCY: no emergency field in the roster whitelist — stays 0.
    // FROM_CACHE: ESP-side hexdb caching was removed — stays 0.
}

}  // namespace m3
