// test/test_settings.cpp — the settings.json parser port (defaults,
// apply_json overlay/validation, malformed-keeps-previous, template
// round-trip). Same rules matrix2 tested; the parser is verbatim.
#include "test_util.h"

#include <string>

#include "core/jsonscan.h"
#include "core/settings.h"

using namespace m2;

static void apply_ok(Settings& s, const std::string& json) {
    std::string err;
    CHECK(s.apply_json(json, &err));
    if (!err.empty()) printf("  err on success: %s\n", err.c_str());
}

static void apply_fail(Settings& s, const std::string& json) {
    std::string err;
    CHECK(!s.apply_json(json, &err));
    CHECK(!err.empty());
}

int main() {
    std::string err;
    // ---- defaults (matrix3: empty credentials, no secrets) ----
    {
        Settings s;
        CHECK(s.wifi_ssid().empty());
        CHECK(s.wifi_password().empty());
        CHECK(s.api_key().empty());
        CHECK(s.country() == "US");
        CHECK(s.lat() == 35.651806);
        CHECK(s.radius_nm() == 10);
        CHECK(s.max_radius_nm() == 250.0);
        CHECK(s.budget() == 0);   // unset BUDGET: 0 = AUTO (adopt)
        CHECK(s.min_interval() == 30);
        CHECK(s.debug_bar() == false);
    }

    // ---- overlay: unknown keys ignored, whitelist applied ----
    {
        Settings s;
        apply_ok(s, "{\"WIFI_SSID\": \"net\", \"API_KEY\": \"kk\", "
                    "\"NOPE\": 12, \"DEBUG_BAR\": true}");
        CHECK(s.wifi_ssid() == "net");
        CHECK(s.api_key() == "kk");
        CHECK(s.debug_bar() == true);
    }

    // ---- malformed document keeps previous settings ----
    {
        Settings s;
        apply_ok(s, "{\"LAT\": 41}");
        apply_fail(s, "{\"LAT\": 42");             // unterminated
        apply_fail(s, "{\"LAT\": 42} garbage");    // trailing data
        apply_fail(s, "not json");
        CHECK(s.lat() == 41.0);                    // previous stays
    }

    // ---- per-key validation: bad value keeps the default ----
    {
        Settings s;
        apply_ok(s, "{\"LAT\": 95, \"LON\": -200, \"RADIUS_NM\": -1, "
                    "\"BUDGET\": 0, \"MAX_RADIUS_NM\": -3}");
        CHECK(s.lat() == 35.651806);       // out of range -> default
        CHECK(s.lon() == -80.961878);
        CHECK(s.radius_nm() == 10);
        CHECK(s.budget() == 0);   // unset BUDGET: 0 = AUTO (adopt)
        CHECK(s.max_radius_nm() == 250.0);
    }

    // ---- DEBUG_BAR forms: bool, number, string 1/true/yes ----
    {
        Settings s;
        apply_ok(s, "{\"DEBUG_BAR\": false}");
        CHECK(s.debug_bar() == false);
        apply_ok(s, "{\"DEBUG_BAR\": 1}");
        CHECK(s.debug_bar() == true);
        apply_ok(s, "{\"DEBUG_BAR\": \"yes\"}");
        CHECK(s.debug_bar() == true);
        apply_ok(s, "{\"DEBUG_BAR\": \"0\"}");
        CHECK(s.debug_bar() == false);
        apply_ok(s, "{\"DEBUG_BAR\": \"banana\"}");   // ignored
        CHECK(s.debug_bar() == false);
    }

    // ---- string caps: wifi password up to 64, country uppercased ----
    {
        Settings s;
        std::string pw(70, 'p');
        std::string js = "{\"WIFI_PASSWORD\": \"" + pw + "\", "
                         "\"COUNTRY\": \"ca\"}";
        apply_ok(s, js);
        CHECK(s.wifi_password().size() == 64);
        CHECK(s.country() == "CA");
    }

    // ---- template round-trip: parses back to the same values ----
    {
        Settings s;
        std::string tpl = settings_template_json();
        apply_ok(s, tpl);
        CHECK(s.lat() == 35.651806);
        CHECK(s.lon() == -80.961878);
        CHECK(s.radius_nm() == 10);
        CHECK(s.budget() == 0);   // unset BUDGET: 0 = AUTO (adopt)
        CHECK(s.min_interval() == 30);
        CHECK(s.debug_bar() == false);
        CHECK(tpl.find("WIFI_SSID") != std::string::npos);
        CHECK(tpl.find("API_KEY") != std::string::npos);
    }

    return report("test_settings");
}
