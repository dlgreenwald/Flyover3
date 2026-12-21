// common.h — shared types, constants and thin hardware interfaces.
//
// Port of the matrix/ CircuitPython app's seam: everything in core/
// is pure C++17 (host-testable, no Arduino headers), and all hardware
// access goes through these interfaces (clock, nvm, socket). The NaN
// convention replaces Python's None for absent numerics.
//
// Layout constants mirror matrix/layout.py; score weights mirror
// matrix/pick.py and the desktop package. Do not re-tune here.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace m2 {

// ---- layout constants (matrix/layout.py) ---------------------------------
constexpr int kWidth = 64;
constexpr int kHeight = 32;
constexpr int kLine2Y = 16;          // second 16px band
constexpr int kIconSlot = 16;        // line-1 icon slot width
constexpr int kTextX = 16;           // line-1 text window x
constexpr int kTextChars = 8;        // 48px / 6px per char
constexpr int kCharW = 6;            // terminal-font character cell

constexpr double kREarthNm = 3440.065;
constexpr double kDetourTolerance = 1.35;

// interest-score weights (matrix/layout.py; the desktop package's)
constexpr double kProxWeight = 2.0;          // closeness to overhead
constexpr double kAltWeight = 1.0;           // lower altitude
constexpr double kRouteWeight = 1.5;         // confirmed route
constexpr double kIntlWeight = 1.0;          // intl endpoint bonus
constexpr double kRouteFailPenalty = -1.0;   // route fails the gate
constexpr double kRarityWeight = 2.0;        // per rarity tier
constexpr double kAltCeilingFt = 35000.0;
constexpr int kShortlist = 6;                // route-resolved per poll
constexpr double kStaleS = 300.0;            // seen_pos age cutoff

// compose colors (matrix/compose.py; bit_depth 3 brightness decision)
struct RGB {
    uint8_t r, g, b;
};
constexpr RGB kFg{128, 128, 128};    // 50% white
constexpr RGB kSky{48, 80, 208};     // saturated blue
constexpr RGB kGreen{0, 128, 0};
constexpr RGB kRed{128, 4, 16};

constexpr double NaN = std::nan("");
constexpr bool isnum(double v) { return !std::isnan(v); }

// ---- wire records ---------------------------------------------------------
// Aircraft fields = matrix/scan.py WHITELIST. String caps cover the
// deployed data shapes (see README): desc is truncated at 47 like the
// CP labels; alt_baro "ground" folds into ground=true (alt stays NaN —
// pick's ac_alt() maps a grounded aircraft to 0 downstream, matching
// the Python _alt).
struct Aircraft {
    char hex[12];
    char reg[16];        // "r"
    char type[12];       // "t"
    char desc[48];
    char flight[12];
    double lat = NaN, lon = NaN;
    double alt = NaN;    // "alt_baro" (0.0 when ground)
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
    char airline[8];
    char source[12];     // "hexdb" | "adsbdb" | "standing"
    bool valid = false;

    void clear() { *this = Route{}; }
};

// state.from_closest output — the display state (also the NVM record)
constexpr int kDataItemsMax = 5;
constexpr int kDataItemLen = 14;
constexpr int kStateTypeLen = 48;
struct FlightState {
    char tail[16];
    char hex[12];
    char type[kStateTypeLen];
    char code[8];        // airline code
    char mil[8];         // military branch tag (icon + label priority)
    char orig[4];
    char dest[4];
    char source[12];
    char callsign[12];
    double pct = NaN;
    double dist = NaN;
    double range = NaN;
    bool landing = false;
    bool on_ground = false;
    double ts = 0.0;
    int data_n = 0;
    char data_items[kDataItemsMax][kDataItemLen];

    void clear() { *this = FlightState{}; }
};

// ---- icon spec (matrix/icons.py) ------------------------------------------
// Art uses the positional palette convention: '.' = palette[0]
// (transparent), remaining chars map in "*#ABC..." order. Rows are
// flattened to a single h*w char block (stride w).
constexpr int kIconPaletteMax = 30;
struct IconSpec {
    uint8_t w, h;
    const char* rows;
    uint8_t palette_n;
    RGB palette[kIconPaletteMax];

    IconSpec() : w(0), h(0), rows(nullptr), palette_n(0) {
        for (int i = 0; i < kIconPaletteMax; ++i) palette[i] = RGB{0, 0, 0};
    }
    // the generated icon tables brace-init with (w, h, rows, palette_n)
    // or (w, h, rows, palette_n, palette-ptr); the 4-arg form leaves the
    // palette zeroed (black) — the 5-arg copies it in
    IconSpec(uint8_t w_, uint8_t h_, const char* rows_, uint8_t n_)
        : w(w_), h(h_), rows(rows_), palette_n(n_) {
        for (int i = 0; i < kIconPaletteMax; ++i) palette[i] = RGB{0, 0, 0};
    }
    IconSpec(uint8_t w_, uint8_t h_, const char* rows_, uint8_t n_,
             const RGB* pal_)
        : w(w_), h(h_), rows(rows_), palette_n(n_) {
        for (int i = 0; i < kIconPaletteMax; ++i)
            palette[i] = (i < n_ && pal_) ? pal_[i] : RGB{0, 0, 0};
    }
};

// ---- draw list (matrix/compose.py) ----------------------------------------
struct DrawCmd {
    enum class Kind : uint8_t { Icon, Scroll, Text, Line };
    Kind kind = Kind::Text;
    // icon
    const IconSpec* icon = nullptr;
    uint8_t icon_x = 0, icon_y = 0;
    RGB tint{};                          // recolors 2-color specs; a=0 none
    bool has_tint = false;
    // text / scroll
    char text[24] = {};
    int x = 0, y = 0;
    RGB color{};
    // line
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// ---- hardware interfaces ---------------------------------------------------
// IClock: epoch seconds (wall) + monotonic ms. Device impl keeps a
// software epoch seeded from NTP / an HTTP Date header; tests inject a
// scripted clock (mirrors the Python tests' fake time).
struct IClock {
    virtual ~IClock() = default;
    virtual double epoch() const = 0;    // wall clock, seconds
    virtual double mono() const = 0;     // monotonic, seconds
};

// INvm was removed with the CircuitPython constraint that required it
// (any FS write triggered auto-reload + CIRCUITPY read-only over USB
// left NVM as the only writable store). matrix2's only persistent
// user data is /settings.cfg on the QSPI flash (device/qspi_settings.h);
// the quota count and the event ring are RAM.

// ISocket: the sliced HTTP client's socket seam. Device impl wraps
// WiFiSSLClient (one TLS connection at a time — the NINA firmware
// guard); the fake scripts the whole exchange for tests.
struct ISocket {
    virtual ~ISocket() = default;
    // DNS+TCP+TLS in one blocking call (accepted loss, ~0.5-6s).
    // Returns true when established.
    virtual bool connect_tls(const char* host, uint16_t port) = 0;
    // Plain TCP (no TLS): the wifi-burn-in ladder step between
    // "association holds" and "TLS works". Default: unsupported.
    virtual bool connect_plain(const char* host, uint16_t port) {
        (void)host;
        (void)port;
        return false;
    }
    virtual int available() = 0;               // bytes waiting (>=0)
    virtual int read(uint8_t* out, int n) = 0; // what's buffered, else 0
    // Request write; >=0 = bytes sent, <0 = failed (HttpClient treats
    // a short/failed write as a connect failure).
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

// near-equality for generated fixtures (NaN==NaN true here)
inline bool isclose(double a, double b, double tol = 1e-6) {
    if (std::isnan(a) && std::isnan(b)) return true;
    if (std::isnan(a) || std::isnan(b)) return false;
    return std::fabs(a - b) <= tol;
}

}  // namespace m2
