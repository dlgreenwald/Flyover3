// state.cpp — port of matrix/state.py: build the display state.
#include "state.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "layout.h"

namespace m2 {

// Python round(): banker's rounding (half to even), the default
// floating-point mode on the host and the SAMD.
static long pyround(double v) { return (long)std::nearbyint(v); }

static bool isdig(char c) { return c >= '0' && c <= '9'; }

// Python _num: tolerant numeric parse; NaN when absent/invalid.
double num(const std::string& v) {
    std::string s = strip(v);
    if (s.empty()) return NaN;
    const char* b = s.c_str();
    char* e = nullptr;
    double d = std::strtod(b, &e);
    if (e == b) return NaN;
    if (*e != '\0') return NaN;  // Python float() rejects trailing junk
    return d;
}

// 3-letter code: IATA when it is exactly 3, else truncated ICAO.
static std::string airport_label(const Airport* ap) {
    if (!ap) return "";
    std::string iata = upper(strip(str_of(ap->iata)));
    if (iata.size() == 3) return iata;
    return upper(strip(str_of(ap->icao))).substr(0, 3);
}

// readsb desc when present, else the bare ICAO type code.
static std::string type_label(const Aircraft& ac) {
    std::string desc = strip(str_of(ac.desc));
    if (!desc.empty()) return desc;
    return upper(strip(str_of(ac.type)));
}

static std::string callsign(const Aircraft& ac) {
    return strip(str_of(ac.flight));
}

// Operator code: route's airline, else a 3-letter airline callsign.
static std::string airline_code(const Aircraft& ac, const Route* route) {
    if (route) {
        std::string a = strip(str_of(route->airline));
        if (!a.empty()) return a;
    }
    std::string cs = callsign(ac);
    std::string head = cs.substr(0, 3);
    if (head.empty()) return "";
    for (char c : head)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return "";
    return head;
}

static void add_item(FlightState* out, const char* buf) {
    if (out->data_n >= kDataItemsMax) return;
    set_str(out->data_items[out->data_n], kDataItemLen, buf);
    ++out->data_n;
}

// Cycling readout: ETE, altitude, speed, range -- whatever returned.
//
// ETE requires a gate-confirmed route: an en-route time toward a
// destination the detour gate rejected is stale-data fiction.
static void fill_data_items(FlightState* out, const Aircraft& ac, double gs,
                            double alt, double dist, const Route* route,
                            bool confirmed) {
    if (confirmed && route && isnum(route->destination.lat)) {
        double d_rem = haversine_nm(ac.lat, ac.lon,
                                    route->destination.lat,
                                    route->destination.lon);
        if (isnum(gs) && gs > 60.0) {
            long total = pyround(d_rem / gs * 60.0);  // minutes
            int hh = (int)(total / 60), mm = (int)(total % 60);
            char buf[32];
            if (hh >= 10)
                snprintf(buf, sizeof(buf), "ETE %dH", hh);
            else
                snprintf(buf, sizeof(buf), "ETE %d:%02d", hh, mm);
            add_item(out, buf);
        }
    }
    if (alt == 0.0) {
        add_item(out, "GND");
    } else if (isnum(alt)) {
        char buf[16];
        if (alt >= 10000.0)
            snprintf(buf, sizeof(buf), "FL%ld", pyround(alt / 100.0));
        else
            snprintf(buf, sizeof(buf), "ALT %ld", pyround(alt));
        add_item(out, buf);
    }
    double tas = ac.tas, ias = ac.ias;
    char buf[16];
    if (isnum(tas)) {
        snprintf(buf, sizeof(buf), "TAS %ld", pyround(tas));
        add_item(out, buf);
    } else if (isnum(ias)) {
        snprintf(buf, sizeof(buf), "IAS %ld", pyround(ias));
        add_item(out, buf);
    } else if (isnum(gs)) {
        snprintf(buf, sizeof(buf), "GS %ld", pyround(gs));
        add_item(out, buf);
    }
    if (isnum(dist)) {
        snprintf(buf, sizeof(buf), "RNG %ld", pyround(dist));
        add_item(out, buf);
    }
}

// Display state for one closest-aircraft record + its (optional) route.
// Returns false when the aircraft carries no usable position.
bool from_closest(const Aircraft& ac, const Route* route, double range_nm,
                  FlightState* out) {
    if (!out) return false;
    double lat = ac.lat, lon = ac.lon;
    if (!isnum(lat) || !isnum(lon)) return false;
    double alt = ac.ground ? 0.0 : (isnum(ac.alt) ? ac.alt : NaN);
    double gs = isnum(ac.gs) ? ac.gs : NaN;
    double rate = isnum(ac.baro_rate) ? ac.baro_rate
                  : (isnum(ac.geom_rate) ? ac.geom_rate : NaN);
    double dist = isnum(ac.dst) ? ac.dst : NaN;  // /v2/closest always reports

    bool landing = landing_imminent(alt, gs, rate);
    RoutePct rp = pct_of_route(lat, lon,
                               route ? &route->origin : nullptr,
                               route ? &route->destination : nullptr,
                               kDetourTolerance);
    bool confirmed = rp.confirmed;
    double pct = confirmed ? rp.pct : NaN;

    out->clear();
    std::string tail = strip(str_of(ac.reg));
    if (tail.empty()) tail = strip(str_of(ac.hex));
    set_str(out->tail, sizeof(out->tail), tail);
    set_str(out->hex, sizeof(out->hex), lower(strip(str_of(ac.hex))));
    set_str(out->type, sizeof(out->type), type_label(ac));
    set_str(out->code, sizeof(out->code), airline_code(ac, route));
    set_str(out->orig, sizeof(out->orig),
            airport_label(route ? &route->origin : nullptr));
    set_str(out->dest, sizeof(out->dest),
            airport_label(route ? &route->destination : nullptr));
    out->pct = pct;
    out->dist = dist;
    out->range = range_nm;
    out->landing = landing;
    out->on_ground = alt == 0.0 && (isnum(gs) ? gs : 0.0) < 60.0;
    set_str(out->source, sizeof(out->source),
            route ? strip(str_of(route->source)) : "");
    set_str(out->callsign, sizeof(out->callsign), callsign(ac));
    fill_data_items(out, ac, gs, alt, dist, route, confirmed);
    return true;
}

// -- military branch decoding -------------------------------------------
// DoD aircraft never carry an airline flag: their callsigns are DoD tail
// numbers or tactical codes, so the branch comes from the tail-number
// FORMAT plus the type code.
struct MilType {
    const char* code;
    const char* branch;
};
static const MilType kMilTypes[] = {
    // Air Force / ANG: the fiscal-year serial airframes
    {"C17", "USAF"}, {"C5", "USAF"}, {"B52", "USAF"}, {"B1", "USAF"},
    {"B2", "USAF"}, {"F15", "USAF"}, {"F16", "USAF"}, {"F22", "USAF"},
    {"KC135", "USAF"}, {"KC10", "USAF"}, {"KC46", "USAF"}, {"E3", "USAF"},
    {"E4", "USAF"}, {"CV22", "USAF"}, {"RQ4", "USAF"}, {"MQ9", "USAF"},
    {"A10", "USAF"}, {"C32", "USAF"}, {"C40", "USAF"}, {"C37", "USAF"},
    {"C145", "USAF"}, {"C146", "USAF"}, {"C21", "USAF"}, {"T38", "USAF"},
    {"U2", "USAF"}, {"E11", "USAF"},
    // Marine Corps: the Marine-exclusive variants
    {"MV22", "USMC"}, {"KC130", "USMC"}, {"AH1Z", "USMC"},
    {"CH53", "USMC"}, {"CH53E", "USMC"}, {"CH53K", "USMC"},
    {"AV8", "USMC"}, {"F35B", "USMC"},
    // Navy: the fleet air arm's exclusive types
    {"P8", "USN"}, {"E6", "USN"}, {"E2", "USN"}, {"C2", "USN"},
    {"EA18", "USN"}, {"F35C", "USN"},
    // Army: rotary + the ISR fixed wings
    {"AH64", "ARMY"}, {"CH47", "ARMY"}, {"UH60", "ARMY"},
    {"HH60", "ARMY"}, {"AH6", "ARMY"}, {"MH6", "ARMY"},
    {"C12", "ARMY"}, {"RC12", "ARMY"}, {"NOA", "ARMY"},
    // Coast Guard
    {"HC130", "USCG"}, {"HC144", "USCG"}, {"MH65", "USCG"},
};

std::string mil_branch(const std::string& tail_in, const std::string& t_in) {
    std::string t = upper(strip(t_in));
    for (const MilType& e : kMilTypes)
        if (t == e.code) return e.branch;
    std::string tail = upper(strip(tail_in));
    // ^\d\d-\d{4}$  -- FY-NNNN: USAF/ANG
    if (tail.size() == 7 && isdig(tail[0]) && isdig(tail[1]) &&
        tail[2] == '-' && isdig(tail[3]) && isdig(tail[4]) &&
        isdig(tail[5]) && isdig(tail[6]))
        return "USAF";
    // ^1[5-7]\d{4}$  -- BuNo: USN (USMC types are pinned above)
    if (tail.size() == 6 && tail[0] == '1' && tail[1] >= '5' &&
        tail[1] <= '7' && isdig(tail[2]) && isdig(tail[3]) &&
        isdig(tail[4]) && isdig(tail[5]))
        return "USN";
    return "";
}

}  // namespace m2
