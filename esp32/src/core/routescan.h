// routescan.h — port of matrix/rscan.py: the buffered route-record
// scanner. One 2KB held buffer per lookup; finish() extracts the two
// airport dicts + airline for whichever shape the serving host gave.
#pragma once

#include <string>

#include "common.h"
#include "jsonscan.h"

namespace m3 {

constexpr int kRouteBufSize = 2048;

class RouteScanner {
public:
    // Fill the held buffer. Returns false on overflow (record too big:
    // the caller treats it as a failed lookup, mirroring _route_full).
    bool feed(const uint8_t* data, int n);
    void reset();
    int len() const { return len_; }

    // (airline, origin, destination) from the buffered record for the
    // serving host's shape: "standing" | "hexdb" | "adsbdb". Returns
    // false when either airport is missing or coordinate-less.
    bool finish(const char* kind, Route* out) const;

    // The shape parsers (public for direct unit tests).
    bool finish_hexdb(Route* out) const;
    bool finish_adsbdb(Route* out) const;
    bool finish_standing(Route* out) const;

private:
    uint8_t buf_[kRouteBufSize];
    int len_ = 0;
};

}  // namespace m3
