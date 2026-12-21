// cfg_map.cpp — settings.json values → tl_cfg packer (pure logic).
#include "cfg_map.h"

#include <cmath>
#include <cstring>

#include "core/common.h"

namespace tlm {

int32_t latlon_e5(double deg) {
    if (!m2::isnum(deg)) return 0;
    // round-half-away, then clamp into i32 (a valid LAT/LON never
    // reaches the limits, but a hostile file must not overflow)
    double v = deg >= 0.0 ? std::floor(deg * 1e5 + 0.5)
                          : std::ceil(deg * 1e5 - 0.5);
    if (v > 2147483647.0) v = 2147483647.0;
    if (v < -2147483648.0) v = -2147483648.0;
    return (int32_t)v;
}

uint16_t range_clamp(double nm, int lo, int hi) {
    if (!m2::isnum(nm)) return (uint16_t)lo;
    long v = (long)std::lround(nm);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return (uint16_t)v;
}

// Copy a capped ASCII field: NUL-padded, truncated at the field width
// (§8: never NUL-guaranteed beyond the width — we zero-fill).
static void put_field(char* dst, size_t width, const char* src) {
    memset(dst, 0, width);
    if (!src) return;
    size_t n = strlen(src);
    if (n > width) n = width;
    memcpy(dst, src, n);
}

void build_cfg(const m2::Settings& s, tl_cfg* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->version = TL_CFG_VER;
    // bit0 routes enabled (no settings key; the tracker's default),
    // bit1 on-ground off, bit2 LOG_LINK off (the UART relay carries
    // the ESP logs; the link sink drains on demand either way)
    out->flags = 0x01;

    std::string country = m2::upper(m2::strip(s.country()));
    put_field(out->country, sizeof(out->country), country.c_str());

    out->lat_e5 = latlon_e5(s.lat());
    out->lon_e5 = latlon_e5(s.lon());

    // base radius 1..250 (§8.3)
    out->range_nm = range_clamp(s.radius_nm(), 1, 250);
    // widening ceiling: 0 means "the default 250"; a real value is
    // clamped into 1..250
    if (s.max_radius_nm() > 0.0)
        out->max_range_nm = range_clamp(s.max_radius_nm(), 1, 250);

    // no settings-file key drives poll_s (the ESP's default cadence
    // wins); MIN_INTERVAL is the pacing floor (0 = ESP's 30)
    out->poll_s = 0;
    out->min_interval_s = range_clamp(s.min_interval(), 0, 86400);
    out->daily_budget =
        range_clamp((double)s.budget(), 0, 65535);  // 0 = 500
    out->alt_min_ft = 0;
    out->alt_max_ft = 0;

    std::string key = s.api_key();
    if (key.size() > sizeof(out->key)) key.resize(sizeof(out->key));
    out->key_len = (uint8_t)key.size();
    memcpy(out->key, key.data(), key.size());  // NOT NUL-terminated

    // watch_cs: no settings key this pass — stays zero ("none")
    std::string ssid = s.wifi_ssid();
    if (ssid.size() > sizeof(out->wifi_ssid))
        ssid.resize(sizeof(out->wifi_ssid));
    out->wifi_ssid_len = (uint8_t)ssid.size();
    memcpy(out->wifi_ssid, ssid.data(), ssid.size());

    std::string pass = s.wifi_password();
    if (pass.size() > sizeof(out->wifi_pass))
        pass.resize(sizeof(out->wifi_pass));
    out->wifi_pass_len = (uint8_t)pass.size();
    memcpy(out->wifi_pass, pass.data(), pass.size());
}

uint32_t cfg_crc(const tl_cfg& c) { return tl_crc32((const uint8_t*)&c, sizeof(c)); }

}  // namespace tlm
