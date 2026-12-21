// routescan.cpp — port of matrix/rscan.py: the buffered route-record
// scanner. One 2KB held buffer per lookup; finish() extracts the two
// airport objects + the airline code for the serving host's shape
// using the scan.py primitives (jsonscan). The record fits one buffer,
// so no compaction.
#include "routescan.h"

#include <cstring>

namespace m3 {

namespace {

constexpr size_t kNpos = (size_t)-1;

// scan.py's buf.find(pattern, from, end)
long find_seq(const uint8_t* buf, size_t from, size_t end, const char* pat) {
    size_t plen = strlen(pat);
    if (plen == 0 || from > end || end - from < plen) return -1;
    for (size_t i = from; i + plen <= end; ++i)
        if (memcmp(buf + i, pat, plen) == 0) return (long)i;
    return -1;
}

// One whitelisted key out of one complete '{...}' object:
// -1 malformed, 0 absent, 1 present (the value in *v).
int parse_key(const uint8_t* buf, size_t a, size_t b, const char* key,
              JVal* v) {
    JVal tmp;
    int r = json_parse_object(buf, a, b, &key, 1, &tmp, 1);
    if (r < 0) return -1;
    if (r == 0) return 0;
    *v = tmp;
    return 1;
}

void set_ap_str(char* dst, size_t cap, const JVal& v) {
    // Python: (o.get(key) or "").strip().upper()
    set_str(dst, cap, upper(strip(v.type == JVal::Type::Str ? v.str() : "")));
}

// The two shapes' airport object: codes + coordinates + country.
Airport build_airport(const uint8_t* buf, size_t a, size_t b,
                      const char* icao_k, const char* iata_k,
                      const char* lat_k, const char* lon_k,
                      const char* country_k) {
    Airport ap;
    ap.clear();
    JVal v;
    if (parse_key(buf, a, b, icao_k, &v) == 1) set_ap_str(ap.icao, sizeof(ap.icao), v);
    if (parse_key(buf, a, b, iata_k, &v) == 1) set_ap_str(ap.iata, sizeof(ap.iata), v);
    if (parse_key(buf, a, b, country_k, &v) == 1)
        set_ap_str(ap.country, sizeof(ap.country), v);
    if (parse_key(buf, a, b, lat_k, &v) == 1) ap.lat = v.number();
    if (parse_key(buf, a, b, lon_k, &v) == 1) ap.lon = v.number();
    return ap;
}

void fill_route(Route* out, const Airport& o, const Airport& de,
                const std::string& airline, const char* source) {
    out->clear();
    out->origin = o;
    out->destination = de;
    set_str(out->airline, sizeof(out->airline), airline);
    set_str(out->source, sizeof(out->source), source);
    out->valid = true;
}

}  // namespace

bool RouteScanner::feed(const uint8_t* data, int n) {
    if (n <= 0) return true;
    if (len_ + n > kRouteBufSize) return false;
    memcpy(buf_ + len_, data, (size_t)n);
    len_ += n;
    return true;
}

void RouteScanner::reset() { len_ = 0; }

bool RouteScanner::finish(const char* kind, Route* out) const {
    if (std::strcmp(kind, "hexdb") == 0) return finish_hexdb(out);
    if (std::strcmp(kind, "adsbdb") == 0) return finish_adsbdb(out);
    return finish_standing(out);
}

bool RouteScanner::finish_standing(Route* out) const {
    // Shape: {"airline_code":"DAL", ..., "_airports":[{...},{...}]}
    long i = find_seq(buf_, 0, (size_t)len_, "\"_airports\"");
    if (i < 0) return false;
    Airport aps[2];
    int found = 0;
    long j = find_seq(buf_, (size_t)i, (size_t)len_, "{");
    while (j >= 0 && found < 2) {
        long e = (long)json_structure_end(buf_, (size_t)j, (size_t)len_);
        if (e < 0) break;
        JVal v;
        int rlat = parse_key(buf_, (size_t)j, (size_t)e + 1, "lat", &v);
        double lat = rlat == 1 ? v.number() : NaN;
        int rlon = parse_key(buf_, (size_t)j, (size_t)e + 1, "lon", &v);
        double lon = rlon == 1 ? v.number() : NaN;
        // obj.get("lat") is not None and obj.get("lon") is not None
        if (rlat >= 0 && rlon >= 0 && isnum(lat) && isnum(lon)) {
            aps[found++] = build_airport(buf_, (size_t)j, (size_t)e + 1,
                                         "icao", "iata", "lat", "lon",
                                         "countryiso2");
            aps[found - 1].lat = lat;
            aps[found - 1].lon = lon;
        }
        j = find_seq(buf_, (size_t)e + 1, (size_t)len_, "{");
    }
    if (found < 2) return false;
    std::string airline;
    long k = find_seq(buf_, 0, (size_t)len_, "\"airline_code\"");
    if (k >= 0) {
        long c = find_seq(buf_, (size_t)k, (size_t)len_, ":");
        if (c >= 0) {
            size_t vs = json_skip_ws(buf_, (size_t)c + 1, (size_t)len_);
            long e = (long)json_string_end(buf_, vs, (size_t)len_);
            if (e >= 0) {
                // _string_end returns the closing-quote index; the value
                // sits between the quotes (scan.py's convention)
                char tmp[64];
                json_unquote(buf_, vs + 1, (size_t)e, tmp, (int)sizeof(tmp));
                airline = strip(tmp);
            }
        }
    }
    fill_route(out, aps[0], aps[1], airline, "standing");
    return true;
}

bool RouteScanner::finish_hexdb(Route* out) const {
    // Shape: {"airports":[{...coords...}, ...]} or the older origin/
    // destination object pair; both carry the coordinates inline.
    Airport aps[2];
    int found = 0;
    long i = find_seq(buf_, 0, (size_t)len_, "\"airports\"");
    if (i >= 0) {
        long j = find_seq(buf_, (size_t)i, (size_t)len_, "{");
        while (j >= 0 && found < 2) {
            long e = (long)json_structure_end(buf_, (size_t)j, (size_t)len_);
            if (e < 0) break;
            JVal v;
            int r = parse_key(buf_, (size_t)j, (size_t)e + 1, "latitude", &v);
            if (r > 0 && isnum(v.number())) {
                aps[found++] = build_airport(buf_, (size_t)j, (size_t)e + 1,
                                             "icao", "iata", "latitude",
                                             "longitude", "country_code");
                aps[found - 1].lat = v.number();
            }
            j = find_seq(buf_, (size_t)e + 1, (size_t)len_, "{");
        }
    } else {
        for (const char* key : {"\"origin\"", "\"destination\""}) {
            long i2 = find_seq(buf_, 0, (size_t)len_, key);
            if (i2 < 0) return false;
            long j = find_seq(buf_, (size_t)i2, (size_t)len_, "{");
            if (j < 0) return false;
            long e = (long)json_structure_end(buf_, (size_t)j, (size_t)len_);
            if (e < 0) return false;
            JVal v;
            int r = parse_key(buf_, (size_t)j, (size_t)e + 1, "latitude", &v);
            if (r <= 0 || !isnum(v.number())) return false;
            aps[found++] = build_airport(buf_, (size_t)j, (size_t)e + 1,
                                         "icao", "iata", "latitude",
                                         "longitude", "country_code");
            aps[found - 1].lat = v.number();
        }
    }
    if (found < 2) return false;
    fill_route(out, aps[0], aps[1], "", "hexdb");
    return true;
}

bool RouteScanner::finish_adsbdb(Route* out) const {
    // Shape: {"response":{"flightroute":{"origin":{...coords...},
    // "destination":{...}, "airline":{"icao":...}}}} -- the origin
    // appears first. The airline object supplies carrier_icao
    // (TL_CSRC_ADSBDB); it is optional.
    Airport aps[2];
    int found = 0;
    for (const char* key : {"\"origin\"", "\"destination\""}) {
        long i = find_seq(buf_, 0, (size_t)len_, key);
        if (i < 0) return false;
        long j = find_seq(buf_, (size_t)i, (size_t)len_, "{");
        if (j < 0) return false;
        long e = (long)json_structure_end(buf_, (size_t)j, (size_t)len_);
        if (e < 0) return false;
        JVal v;
        int r = parse_key(buf_, (size_t)j, (size_t)e + 1, "latitude", &v);
        if (r <= 0 || !isnum(v.number())) return false;
        aps[found++] = build_airport(buf_, (size_t)j, (size_t)e + 1,
                                     "icao_code", "iata_code", "latitude",
                                     "longitude", "country_iso_name");
        aps[found - 1].lat = v.number();
    }
    // carrier: flightroute.airline.icao (the record stays valid without
    // it — GA/private flights have no airline object at all)
    std::string airline;
    long ai = find_seq(buf_, 0, (size_t)len_, "\"airline\"");
    if (ai >= 0) {
        long aj = find_seq(buf_, (size_t)ai, (size_t)len_, "{");
        if (aj >= 0) {
            long ae = (long)json_structure_end(buf_, (size_t)aj,
                                               (size_t)len_);
            if (ae >= 0) {
                JVal v;
                if (parse_key(buf_, (size_t)aj, (size_t)ae + 1, "icao",
                              &v) == 1 &&
                    v.type == JVal::Type::Str)
                    airline = strip(v.str());
            }
        }
    }
    fill_route(out, aps[0], aps[1], airline, "adsbdb");
    return true;
}

}  // namespace m3
