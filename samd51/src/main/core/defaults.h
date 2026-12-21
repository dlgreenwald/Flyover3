// defaults.h — matrix3's compiled-in settings defaults.
//
// matrix2 generated these from config.h + a GITIGNORED secrets.h
// (tools/gen_secrets.py). matrix3 keeps the same non-secret observer
// constants but leaves the credentials EMPTY: the WiFi credentials
// and the API key are provisioned by editing settings.json on the
// USB drive (D3) — no secrets in the tree, ever. The first-boot
// settings.json therefore starts with blank WiFi/key fields; the
// user fills them in (README.txt on the drive explains).
//
// If you want compiled-in credentials like matrix2 had, add the
// defines to a gitignored header and include it here.
#pragma once

#define M3_WIFI_SSID      ""
#define M3_WIFI_PASSWORD  ""
#define M3_API_KEY        ""

namespace m3 {

inline constexpr double kLat = 35.651806;
inline constexpr double kLon = -80.961878;
inline constexpr double kRadiusNm = 10;
inline constexpr double kMaxRadiusNm = 250.0;
inline constexpr int kBudget = 0;  // 0 = AUTO: adopt the API's
                                   // x-ratelimit-limit as the budget
inline constexpr double kMinInterval = 30;
inline constexpr const char* kCountry = "US";
inline constexpr bool kDebugBar = false;

}  // namespace m3
