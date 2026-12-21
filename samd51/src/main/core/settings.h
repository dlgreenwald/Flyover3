// settings.h — the user-provisionable settings store (pure logic).
//
// Purpose: the API key, WiFi credentials and the observation params
// are user data that must be changeable WITHOUT a rebuild. The device
// mounts the 2MB QSPI flash as a USB drive (TinyUSB MSC) holding
// settings.json — the CIRCUITPY workflow, minus CircuitPython. The
// file is a FLAT JSON object keyed by kSettingKeys; the whitelisted
// jsonscan parser reads it (no parse-tree dependency, strict JSON —
// no comments; key documentation lives in the drive's README.txt and
// this header).
//
// Boot resolution order: compiled-in defaults (defaults.h)
// <- settings.json. matrix3 amendment (SPEC §3.1): EVERY key applies
// live — the device pushes the changed values to the ESP32 with
// CFG_SET instead of rebooting; only DEBUG_BAR stays M4-local
// (and it too applies live).
#pragma once

#include <string>
#include <vector>

#include "common.h"

namespace m2 {

// The provisionable keys (matrix/settings.toml's set). Unknown keys
// in the file are ignored (forward compatibility).
//
//   WIFI_SSID / WIFI_PASSWORD  — join credentials (reboot to apply)
//   API_KEY                    — adsb.lol feeder key (applies LIVE)
//   LAT / LON                  — observer position (degrees, reboot)
//   RADIUS_NM / MAX_RADIUS_NM  — base search radius / widening ceiling
//   BUDGET                     — daily request budget (500 anon tier)
//   MIN_INTERVAL               — pacing floor (seconds)
//   COUNTRY                    — observer ISO country (intl bonus)
//   DEBUG_BAR                  — "1"/"true"/"yes" = 20px countdown bar
constexpr const char* kSettingKeys[] = {
    "WIFI_SSID", "WIFI_PASSWORD", "API_KEY",
    "LAT", "LON", "RADIUS_NM", "MAX_RADIUS_NM",
    "BUDGET", "MIN_INTERVAL", "COUNTRY", "DEBUG_BAR",
};
constexpr int kSettingKeysN =
    (int)(sizeof(kSettingKeys) / sizeof(kSettingKeys[0]));

// Typed accessors over the merged runtime view: compiled-in default,
// then the provisioned value. Per-key validation: a bad number or an
// out-of-range value IGNORES that key and keeps the default (a
// hand-edited settings.json must never break the boot); malformed
// JSON rejects the whole file (err says why, the previous settings
// stay in force).
class Settings {
public:
    // defaults: the compiled-in constants (config.h + secrets.h)
    explicit Settings();

    // Parse + apply a settings.json body. Returns false with *err set
    // when the document is malformed. Unknown keys: skipped.
    bool apply_json(const std::string& text, std::string* err);

    std::string wifi_ssid() const { return wifi_ssid_; }
    std::string wifi_password() const { return wifi_password_; }
    std::string api_key() const { return api_key_; }
    std::string country() const { return country_; }
    double lat() const { return lat_; }
    double lon() const { return lon_; }
    double radius_nm() const { return radius_nm_; }
    double max_radius_nm() const { return max_radius_nm_; }
    int budget() const { return budget_; }
    double min_interval() const { return min_interval_; }
    bool debug_bar() const { return debug_bar_; }

private:
    std::string wifi_ssid_, wifi_password_, api_key_, country_;
    double lat_, lon_, radius_nm_, max_radius_nm_;
    int budget_;
    double min_interval_;
    bool debug_bar_;
};

// The default settings.json written to the drive on first boot (all
// keys present at their compiled-in values).
std::string settings_template_json();

}  // namespace m2
