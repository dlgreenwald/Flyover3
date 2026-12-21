// routes.h — port of matrix/fetch.py's route chain + RouteCache.
//
// resolve_route ordering (callsign shape decides the chain):
//   airlines: standing-data first (the CURRENT leg; hexdb/adsbdb carry
//             the schedule, wrong for rotating flight numbers), then
//             adsbdb. hexdb dropped for airlines (stale/404-prone).
//   N-tails (US registration as callsign): adsbdb (the source that
//             answers), then hexdb (guaranteed 404, but harmless).
//
// normalize_route: None when either airport is missing/coordinate-less.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "common.h"
#include "http.h"
#include "routescan.h"

namespace m3 {

bool n_tail(const std::string& callsign);   // ^N\d

Route normalize_route(const std::string& source, const Airport& origin,
                      const Airport& dest, const std::string& airline = "");

// (host, path) for this callsign — honors the shape ordering above.
struct RouteHost {
    const char* host;
    std::string path;
    const char* kind;     // RouteScanner::finish kind for this host
};
RouteHost route_host(const std::string& callsign, bool fallback);

// One blocking lookup via a fresh HttpClient (used by tests and the
// host emulator; the device poller walks the sliced states itself).
bool fetch_route_blocking(ISocket* sock, const std::string& callsign,
                          bool fallback, Route* out);

// ---- RouteCache (fetch.RouteCache) ------------------------------------------
// Bounded callsign -> route cache. Route-resolving a whole shortlist
// uncached is up to 18 requests per poll; the cache keeps repeats free.
// A callsign resolved in the last TTL skips its lookup entirely (the
// SAME aircraft tracks for 3+ polls).
class RouteCache {
public:
    RouteCache(double ttl_s = 6 * 3600.0, int max_entries = 8);

    // (found, route): the cached route WITHOUT resolving.
    bool peek(const std::string& callsign, const Route** route);
    void store(const std::string& callsign, const Route* route);
    size_t size() const { return entries_.size(); }

private:
    struct Ent {
        Route route;
        double t;
    };
    double ttl_;
    int max_;
    std::map<std::string, Ent> entries_;
};

}  // namespace m3
