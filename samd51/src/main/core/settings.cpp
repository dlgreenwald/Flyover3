// settings.cpp — the settings.json parse/merge logic (pure, no IO).
//
// The device layer (device/qspi_settings.cpp) reads /settings.json off
// the QSPI MSC drive and calls apply_json(); settings_template_json()
// is the first-boot file it writes.
//
// Parsing uses jsonscan's primitives directly (not a per-key
// json_parse_object walk like roster.cpp) because settings need three
// things that whitelisted JVal extraction cannot express:
//   - key identity: json_parse_object appends hits in doc order with
//     no key recorded, and a settings file has arbitrary order/subsets
//   - WIFI_PASSWORD's 64-char cap (JVal strings cap at kJValStrCap=48)
//   - JSON true/false for DEBUG_BAR: both fold to a NaN number token,
//     so the raw literal is inspected here
#include <cmath>
#include <cstdio>
#include <cstring>

#include "defaults.h"
#define M2_WIFI_SSID M3_WIFI_SSID
#define M2_WIFI_PASSWORD M3_WIFI_PASSWORD
#define M2_API_KEY M3_API_KEY
#include "jsonscan.h"
#include "settings.h"

namespace m2 {
namespace {

constexpr size_t kNpos = (size_t)-1;
// max string value length on apply (WIFI_PASSWORD 64, per contract)
constexpr size_t kStrCap = 64;

// One member's value from the settings document (Null = absent or a
// structure, which the per-key rules all ignore).
struct SettingVal {
    JVal::Type type = JVal::Type::Null;
    std::string s;          // unescaped body (type Str)
    double num = NaN;       // (type Num/Bool)
};

// Token index in kSettingKeys, or -1 when unknown (forward compat).
int key_index(const char* key, size_t len) {
    for (int k = 0; k < kSettingKeysN; ++k)
        if (std::strlen(kSettingKeys[k]) == len &&
            std::memcmp(kSettingKeys[k], key, len) == 0)
            return k;
    return -1;  // not on the whitelist
}

std::string capped(const std::string& v, size_t cap) {
    return v.size() > cap ? v.substr(0, cap) : v;
}

std::string jstr(const char* s) {
    std::string out = "\"";
    for (const char* p = s; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            out += '\\';
            out += (char)c;
        } else if (c < 0x20) {
            char esc[8];
            std::snprintf(esc, sizeof(esc), "\\u%04x", c);
            out += esc;
        } else {
            out += (char)c;
        }
    }
    return out + "\"";
}

std::string jnum(double v) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

}  // namespace

Settings::Settings()
    : wifi_ssid_(M2_WIFI_SSID),
      wifi_password_(M2_WIFI_PASSWORD),
      api_key_(M2_API_KEY),
      country_(m3::kCountry),
      lat_(m3::kLat),
      lon_(m3::kLon),
      radius_nm_(m3::kRadiusNm),
      max_radius_nm_(m3::kMaxRadiusNm),
      budget_(m3::kBudget),
      min_interval_(m3::kMinInterval),
      debug_bar_(m3::kDebugBar) {}

bool Settings::apply_json(const std::string& text, std::string* err) {
    if (err) err->clear();
    auto fail = [err](const char* why) {
        if (err) *err = why;
        return false;
    };
    const uint8_t* b = (const uint8_t*)text.data();
    const size_t end = text.size();
    size_t i = json_skip_ws(b, 0, end);
    if (i >= end || b[i] != '{')
        return fail("settings.json: not a JSON object");
    size_t close = json_structure_end(b, i, end);
    if (close == kNpos)
        return fail("settings.json: unterminated object");
    for (size_t k = close + 1; k < end; ++k) {
        uint8_t c = b[k];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return fail("settings.json: trailing data after object");
    }

    // Walk the members into a scratch overlay first: a malformed token
    // after an earlier valid one must leave the previous settings in
    // force (whole-document rule).
    SettingVal vals[kSettingKeysN];
    ++i;                                   // past '{'
    while (true) {
        i = json_skip_ws(b, i, close);
        if (i >= close)
            return fail("settings.json: unterminated object");
        if (b[i] == '}') break;
        if (b[i] != '"')
            return fail("settings.json: expected a key string");
        size_t key_end = json_string_end(b, i, close);
        if (key_end == kNpos)
            return fail("settings.json: unterminated string");
        // (key_end - i - 1) is the raw key length; cap keeps a long
        // unknown key from truncating onto a whitelist name
        char key[24];
        const size_t raw_len = key_end - i - 1;
        if (raw_len < sizeof(key)) {
            json_unquote(b, i + 1, key_end, key, (int)sizeof(key));
        } else {
            key[0] = '\0';                 // over-long: unknown
        }
        const int idx = raw_len < sizeof(key)
                            ? key_index(upper(std::string(key)).c_str(),
                                        raw_len)
                            : kNpos;
        i = json_skip_ws(b, key_end + 1, close);
        if (i >= close || b[i] != ':')
            return fail("settings.json: missing ':'");
        i = json_skip_ws(b, i + 1, close);
        if (i >= close)
            return fail("settings.json: missing value");
        SettingVal v;
        if (b[i] == '"') {
            size_t vend = json_string_end(b, i, close);
            if (vend == kNpos)
                return fail("settings.json: unterminated string");
            v.type = JVal::Type::Str;
            char buf[256];
            json_unquote(b, i + 1, vend, buf, (int)sizeof(buf));
            v.s = buf;
            i = vend + 1;
        } else if (b[i] == '{' || b[i] == '[') {
            // whitelisted keys are flat: a structure is walked over
            // and ignored per-key
            size_t vend = json_structure_end(b, i, close);
            if (vend == kNpos)
                return fail("settings.json: unterminated structure");
            i = vend + 1;
        } else {
            size_t j = i;
            while (j < close && b[j] != ',' && b[j] != '}') ++j;
            std::string tok((const char*)b + i, j - i);
            const std::string t = lower(strip(tok));
            if (t == "true" || t == "false") {
                v.type = JVal::Type::Bool;
                v.num = t == "true" ? 1.0 : 0.0;
            } else if (t == "null") {
                // stays Null: an explicit null is ignored per-key
            } else {
                v.type = JVal::Type::Num;
                v.num = json_number(b, i, j);   // NaN for garbage
            }
            i = j;
        }
        i = json_skip_ws(b, i, close);
        // a token running to close ended at the object's closing brace
        const uint8_t term = i >= close ? '}' : b[i];
        if (term == ',') {
            ++i;
        } else if (term != '}') {
            return fail("settings.json: expected ',' or '}'");
        }
        if (idx >= 0) vals[idx] = v;           // duplicate key: last wins
        if (term == '}') break;
    }

    for (int k = 0; k < kSettingKeysN; ++k) {
        if (vals[k].type == JVal::Type::Null) continue;
        const std::string key_s(kSettingKeys[k]);
        const SettingVal& v = vals[k];
        if (v.type == JVal::Type::Str) {
            if (key_s == "WIFI_SSID")
                wifi_ssid_ = capped(v.s, kStrCap);
            else if (key_s == "WIFI_PASSWORD")
                wifi_password_ = capped(v.s, kStrCap);
            else if (key_s == "API_KEY")
                api_key_ = capped(v.s, kStrCap);
            else if (key_s == "COUNTRY")
                country_ = capped(upper(strip(v.s)), 8);
            else if (key_s == "DEBUG_BAR") {
                // the "1"/"true"/"yes" rule (case-insensitive); anything
                // else is ignored and keeps the current value
                const std::string t = lower(strip(v.s));
                if (t == "1" || t == "true" || t == "yes")
                    debug_bar_ = true;
                else if (t == "0" || t == "false" || t == "no")
                    debug_bar_ = false;
            }
        } else if (v.type == JVal::Type::Bool) {
            if (key_s == "DEBUG_BAR") debug_bar_ = v.num != 0.0;
        } else if (v.type == JVal::Type::Num) {
            const double n = v.num;
            // any non-finite (strtod overflow "1e999", "inf" spellings)
            // is a bad number
            if (!std::isfinite(n)) continue;
            if (key_s == "LAT") {
                if (-90.0 <= n && n <= 90.0) lat_ = n;
            } else if (key_s == "LON") {
                if (-180.0 <= n && n <= 180.0) lon_ = n;
            } else if (key_s == "RADIUS_NM") {
                if (n > 0.0) radius_nm_ = n;
            } else if (key_s == "MAX_RADIUS_NM") {
                if (n > 0.0) max_radius_nm_ = n;
            } else if (key_s == "BUDGET") {
                if (n >= 1.0) budget_ = (int)n;
            } else if (key_s == "MIN_INTERVAL") {
                min_interval_ = n;
            } else if (key_s == "DEBUG_BAR") {
                // the string rule's numeric form: 1/0, anything else
                // ignored
                if (n == 1.0) debug_bar_ = true;
                else if (n == 0.0) debug_bar_ = false;
            }
        }
    }
    return true;
}

std::string settings_template_json() {
    // one line per key, all 11 at the compiled-in defaults
    std::string o = "{\n";
    o += "  \"WIFI_SSID\": " + jstr(M2_WIFI_SSID) + ",\n";
    o += "  \"WIFI_PASSWORD\": " + jstr(M2_WIFI_PASSWORD) + ",\n";
    o += "  \"API_KEY\": " + jstr(M2_API_KEY) + ",\n";
    o += "  \"LAT\": " + jnum(m3::kLat) + ",\n";
    o += "  \"LON\": " + jnum(m3::kLon) + ",\n";
    o += "  \"RADIUS_NM\": " + jnum(m3::kRadiusNm) + ",\n";
    o += "  \"MAX_RADIUS_NM\": " + jnum(m3::kMaxRadiusNm) + ",\n";
    o += "  \"BUDGET\": " + std::to_string(m3::kBudget) + ",\n";
    o += "  \"MIN_INTERVAL\": " + jnum(m3::kMinInterval) + ",\n";
    o += "  \"COUNTRY\": " + jstr(m3::kCountry) + ",\n";
    o += std::string("  \"DEBUG_BAR\": ") + (m3::kDebugBar ? "true" : "false") +
         "\n";
    o += "}\n";
    return o;
}

}  // namespace m2
