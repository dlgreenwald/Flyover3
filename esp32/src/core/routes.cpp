// routes.cpp — port of matrix/fetch.py's route chain + RouteCache.
//
// resolve_route ordering (callsign shape decides the chain):
//   airlines: standing-data first (the CURRENT leg; hexdb/adsbdb carry
//             the schedule, wrong for rotating flight numbers), then
//             adsbdb. hexdb dropped for airlines (stale/404-prone).
//   N-tails (US registration as callsign): adsbdb (the source that
//             answers), then hexdb (guaranteed 404, but harmless).
//
// fetch_route_blocking is the host/emulator chain (one blocking
// lookup); the device poller walks the sliced states itself and owns
// the retry/fallback chain — none of that lives in here.
#include <chrono>
#include <cstring>
#include <functional>

#include "routes.h"

namespace m3 {

// ---- helpers ----------------------------------------------------------------

bool n_tail(const std::string& callsign) {
    return callsign.size() >= 2 && callsign[0] == 'N' &&
           callsign[1] >= '0' && callsign[1] <= '9';
}

Route normalize_route(const std::string& source, const Airport& origin,
                      const Airport& dest, const std::string& airline) {
    Route r;                          // valid = false
    if (!isnum(origin.lat) || !isnum(dest.lat)) return r;
    r.origin = origin;
    r.destination = dest;
    set_str(r.airline, sizeof(r.airline), airline);
    set_str(r.source, sizeof(r.source), source);
    r.valid = true;
    return r;
}

RouteHost route_host(const std::string& callsign, bool fallback) {
    if (fallback) {
        if (n_tail(callsign))
            return {"hexdb.io", "/api/v2/routes/" + callsign, "hexdb"};
        return {"api.adsbdb.com", "/v0/callsign/" + callsign, "adsbdb"};
    }
    if (n_tail(callsign))
        return {"api.adsbdb.com", "/v0/callsign/" + callsign, "adsbdb"};
    return {"vrs-standing-data.adsb.lol",
            "/routes/" + callsign.substr(0, 2) + "/" + callsign + ".json",
            "standing"};
}

// ---- one blocking route lookup ----------------------------------------------

bool fetch_route_blocking(ISocket* sock, const std::string& callsign,
                          bool fallback, Route* out) {
    if (!sock || !out) return false;
    std::string cs = upper(strip(callsign));
    if (cs.empty()) return false;
    RouteHost rh = route_host(cs, fallback);

    HttpClient http(sock);
    RouteScanner scan;
    bool full = false;                 // record did not fit the held buffer
    http.set_on_body([&scan, &full](const uint8_t* data, int n) {
        if (!scan.feed(data, n)) full = true;
    });
    http.set_drop_non_200(true);
    http.set_max_s(60.0);
    if (http.start(rh.host, rh.path.c_str()) != 0) return false;
    for (long iter = 0; iter < 100000; ++iter) {
        int r = http.step();
        if (r < 0) break;              // complete (or gave up)
        // r == 0 (nothing ready) keeps polling; the cap bounds a wedged
        // socket's hot spin, max_s bounds the wall time
    }
    bool ok = false;
    if (!http.dropped() && http.result().status == 200 && !full) {
        Route r;
        if (scan.finish(rh.kind, &r)) {
            // the blocking chain's source names (fetch_route_*)
            const char* src = std::strcmp(rh.kind, "adsbdb") == 0 ? "adsbdb"
                              : std::strcmp(rh.kind, "hexdb") == 0 ? "hexdb"
                                                                   : "standing";
            set_str(r.source, sizeof(r.source), src);
            r.valid = true;
            *out = r;
            ok = true;
        }
    }
    http.close();
    return ok;
}

// ---- RouteCache -------------------------------------------------------------

namespace {
// monotonic "now" for TTL math. IClock is not a member (frozen
// contract); default is steady_clock, tests inject determinism via
// set_cache_now_hook (main.cpp needs no hook on device).
std::function<double()> g_cache_now;
}  // namespace

void set_cache_now_hook(std::function<double()> fn) {
    g_cache_now = std::move(fn);
}

namespace {
double cache_now() {
    if (g_cache_now) return g_cache_now();
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

RouteCache::RouteCache(double ttl_s, int max_entries)
    : ttl_(ttl_s), max_(max_entries) {}

bool RouteCache::peek(const std::string& callsign, const Route** route) {
    if (route) *route = nullptr;
    std::string cs = upper(strip(callsign));
    if (cs.empty()) return false;
    auto it = entries_.find(cs);
    if (it == entries_.end()) return false;
    if (cache_now() - it->second.t >= ttl_) return false;
    if (route) *route = &it->second.route;
    return true;
}

void RouteCache::store(const std::string& callsign, const Route* route) {
    std::string cs = upper(strip(callsign));
    if (cs.empty()) return;
    Ent& e = entries_[cs];
    e.t = cache_now();
    e.route = route ? *route : Route{};    // the FINAL route, None included
    while ((int)entries_.size() > max_) {
        auto oldest = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it)
            if (it->second.t < oldest->second.t) oldest = it;
        entries_.erase(oldest);
    }
}

}  // namespace m3
