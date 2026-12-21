// test/test_cfg_map.cpp — the settings -> tl_cfg packer (§3.1/§8.3).
#include "test_util.h"

#include <string.h>

#include "tb_link/link.h"
#include "core/cfg_map.h"
#include "core/settings.h"

using namespace m2;

int main() {
    // defaults pack
    Settings s;
    tl_cfg c;
    tlm::build_cfg(s, &c);
    CHECK(c.version == TL_CFG_VER);
    CHECK(c.flags == 0x01);                       // routes enabled
    CHECK_STR(c.country, "US");
    CHECK(c.lat_e5 == 3565181);                   // 35.651806 x 1e5, rounded
    CHECK(c.lon_e5 == -8096188);
    CHECK(c.range_nm == 10);
    CHECK(c.max_range_nm == 250);
    CHECK(c.poll_s == 0);
    CHECK(c.min_interval_s == 30);
    CHECK(c.daily_budget == 0);   // unset BUDGET: 0 = AUTO (adopt)
    CHECK(c.alt_min_ft == 0 && c.alt_max_ft == 0);
    CHECK(c.key_len == 0);
    CHECK(c.wifi_ssid_len == 0 && c.wifi_pass_len == 0);
    for (int i = 0; i < 9; ++i) CHECK(c.watch_cs[i] == 0);

    // crc of the packed struct is stable + used for convergence
    uint32_t crc1 = tlm::cfg_crc(c);
    CHECK(crc1 == tl_crc32((const uint8_t*)&c, sizeof(c)));
    CHECK(tlm::cfg_crc(c) == crc1);

    // a changed setting changes the crc (the CFG_SET trigger)
    Settings s2 = s;
    std::string err;
    CHECK(s2.apply_json("{\"LAT\": 40.5, \"API_KEY\": \"k\", "
                        "\"WIFI_SSID\": \"net\", \"WIFI_PASSWORD\": "
                        "\"pw\"}", &err));
    CHECK(err.empty());
    tl_cfg c2;
    tlm::build_cfg(s2, &c2);
    uint32_t crc2 = tlm::cfg_crc(c2);
    CHECK(crc2 != crc1);
    CHECK(c2.lat_e5 == 4050000);
    CHECK(c2.key_len == 1 && c2.key[0] == 'k');
    CHECK(c2.wifi_ssid_len == 3 && memcmp(c2.wifi_ssid, "net", 3) == 0);
    CHECK(c2.wifi_pass_len == 2 && memcmp(c2.wifi_pass, "pw", 2) == 0);

    // clamping: radius 1..250, budget caps, key capped at 64
    Settings s3 = s;
    CHECK(s3.apply_json("{\"RADIUS_NM\": 9999, \"MAX_RADIUS_NM\": 0.5, "
                        "\"BUDGET\": 70000, \"MIN_INTERVAL\": -5, "
                        "\"LAT\": 95, \"LON\": -200, "
                        "\"API_KEY\": \"" + std::string(70, 'x') + "\"}",
                        &err));
    CHECK(err.empty());
    tl_cfg c3;
    tlm::build_cfg(s3, &c3);
    CHECK(c3.range_nm == 250);
    CHECK(c3.max_range_nm == 1);        // 0.5 rounds into the 1..250 clamp
    CHECK(c3.min_interval_s == 0);
    CHECK(c3.lat_e5 == 3565181);        // out-of-range LAT keeps default
    CHECK(c3.lon_e5 == -8096188);
    CHECK(c3.key_len == 64);            // key capped at the field width
    for (int i = 0; i < 64; ++i) CHECK(c3.key[i] == 'x');

    // negative coordinates round half-away correctly
    CHECK(tlm::latlon_e5(-80.9618755) == -8096188);  // -8096187.55 -> ceil away
    CHECK(tlm::latlon_e5(0.000005) == 1);
    CHECK(tlm::latlon_e5(90.0) == 9000000);

    return report("test_cfg_map");
}
