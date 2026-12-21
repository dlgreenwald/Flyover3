// common.h — shared pure-logic types and thin hardware interfaces for
// the ESP32 core pipeline. Ported from matrix2/src/core/common.h and
// trimmed to what the ESP build uses: wire records (Aircraft, Airport,
// Route), the pick/scan constants, and the IClock/ISocket seams.
// Everything here is pure C++17 (host-testable, no Arduino/IDF headers).
#pragma once

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace m3 {

constexpr double kREarthNm = 3440.065;
constexpr double kDetourTolerance = 1.35;

// interest-score weights (matrix/layout.py; the desktop package's —
// do not re-tune here)
constexpr double kProxWeight = 2.0;
constexpr double kAltWeight = 1.0;
constexpr double kRouteWeight = 1.5;
constexpr double kIntlWeight = 1.0;
constexpr double kRouteFailPenalty = -1.0;
constexpr double kRarityWeight = 2.0;
constexpr double kAltCeilingFt = 35000.0;
constexpr int kShortlist = 6;                // route-resolved per poll
constexpr double kStaleS = 300.0;            // seen_pos age cutoff

constexpr double NaN = std::nan("");
inline bool isnum(double v) { return !std::isnan(v); }

// ---- wire records ---------------------------------------------------------
// Aircraft fields = matrix/scan.py WHITELIST (also SPEC §17). alt_baro
// "ground" folds into ground=true (alt stays NaN — pick's ac_alt maps
// a grounded aircraft to 0 downstream).
struct Aircraft {
    char hex[12];
    char reg[16];        // "r"
    char type[12];       // "t" — ICAO type designator when the feed has it
    char desc[48];
    char flight[12];
    double lat = NaN, lon = NaN;
    double alt = NaN;    // "alt_baro" (NaN when "ground")
    bool ground = false;
    double gs = NaN, ias = NaN, tas = NaN;
    double baro_rate = NaN, geom_rate = NaN;
    double dst = NaN, seen_pos = NaN;

    void clear() { *this = Aircraft{}; }
};

struct Airport {
    char icao[8];
    char iata[8];
    char country[4];     // ISO code
    double lat = NaN, lon = NaN;

    void clear() { *this = Airport{}; }
};

struct Route {
    Airport origin;
    Airport destination;
    char airline[8];     // airline ICAO (adsbdb) / airline_code (standing)
    char source[12];     // "adsbdb" | "standing" | "hexdb"
    bool valid = false;

    void clear() { *this = Route{}; }
};

// ---- hardware interfaces ---------------------------------------------------
// IClock: epoch seconds (wall) + monotonic seconds. The device impl
// (device/clock_esp) is SNTP-first with an HTTP-Date software offset;
// tests inject a scripted clock.
struct IClock {
    virtual ~IClock() = default;
    virtual double epoch() const = 0;    // wall clock, seconds
    virtual double mono() const = 0;     // monotonic, seconds
};

// ISocket: the sliced HTTP client's socket seam. Device impl wraps
// WiFiClientSecure; ONE TLS connection at a time is enforced by
// construction (the fetch pipeline is a single task and the only user).
struct ISocket {
    virtual ~ISocket() = default;
    // DNS+TCP+TLS in one blocking call. Returns true when established.
    virtual bool connect_tls(const char* host, uint16_t port) = 0;
    // Plain TCP (unused on the ESP build; kept for HttpClient parity).
    virtual bool connect_plain(const char* host, uint16_t port) {
        (void)host;
        (void)port;
        return false;
    }
    virtual int available() = 0;               // bytes waiting (>=0)
    virtual int read(uint8_t* out, int n) = 0; // what's buffered, else 0
    // Request write; >=0 = bytes sent, <0 = failed.
    virtual int write(const uint8_t* data, int n) {
        (void)data;
        (void)n;
        return -1;
    }
    virtual bool connected() = 0;
    virtual void stop() = 0;                   // close (clears TLS slot)
};

// ---- small helpers ---------------------------------------------------------
inline void set_str(char* dst, size_t cap, const std::string& v) {
    snprintf(dst, cap, "%s", v.c_str());
}
inline std::string str_of(const char* s) { return s ? s : ""; }

// Python str.strip() for ASCII
inline std::string strip(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}
inline std::string upper(const std::string& s) {
    std::string r = s;
    for (char& c : r)
        if (c >= 'a' && c <= 'z') c -= 32;
    return r;
}
inline std::string lower(const std::string& s) {
    std::string r = s;
    for (char& c : r)
        if (c >= 'A' && c <= 'Z') c += 32;
    return r;
}

// Python _num: tolerant numeric parse; NaN when absent/invalid.
inline double num(const std::string& v) {
    std::string s = strip(v);
    if (s.empty()) return NaN;
    const char* b = s.c_str();
    char* e = nullptr;
    double d = std::strtod(b, &e);
    if (e == b || *e != '\0') return NaN;   // float() rejects trailing junk
    return d;
}

}  // namespace m3
