// typecache.cpp — port of matrix/typecache.py against the generated
// type_labels table (the CP read types/<CODE> per lookup; the table
// holds the same display-ready strings, derivation baked in).
//
// Provisioned overrides: when a label provider is installed (the
// device's USB-drive backend), types/<CODE> from the drive wins over
// the compiled-in table — curation updates become file copies. The
// provider reads per lookup (the proven CP pattern); unset natively,
// the table alone answers.
#include "typecache.h"

#include "layout.h"           // normalize_type (the unknown-code fallback)
#include "../generated/tables.h"

namespace m2 {

namespace {

LabelProvider g_label_provider = nullptr;

// the hexdb model sometimes carries an ADS-B suffix: "737NG 823/W"
std::string trim_adsb_suffix(const std::string& model) {
    size_t i = model.rfind('/');
    if (i != std::string::npos && i > 0 && model.size() - i <= 4) {
        std::string head = model.substr(0, i);
        while (!head.empty() &&
               (head.back() == ' ' || head.back() == '\t' ||
                head.back() == '\r' || head.back() == '\n'))
            head.pop_back();  // Python rstrip()
        return head;
    }
    return model;
}

// CircuitPython's re matched NOTHING on device (observed), so the
// reference validates codes with a plain character scan — kept here.
bool valid_code(const std::string& code) {
    if (code.empty() || code.size() > 4) return false;
    for (char c : code) {
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!ok) return false;
    }
    return true;
}

int type_n() { return (int)(sizeof(kTypeData) / sizeof(kTypeData[0])); }

}  // namespace

std::string typecache_get(const std::string& code) {
    std::string want = strip(upper(code));
    if (!valid_code(want)) return "";
    std::string label;
    if (g_label_provider && g_label_provider(want, &label) &&
        !strip(label).empty())
        return strip(label);
    for (int i = 0; i < type_n(); ++i)
        if (want == kTypeData[i].code) return kTypeData[i].label;
    return "";
}

void set_type_label_provider(LabelProvider fn) { g_label_provider = fn; }

std::string typecache_resolve(const std::string& code,
                              const std::string& maker,
                              const std::string& model,
                              const std::string& icao_type_code) {
    std::string c = strip(upper(code));
    std::string mk = strip(maker);
    std::string mdl = strip(trim_adsb_suffix(model));
    if (!icao_type_code.empty()) {  // trust hexdb's code
        std::string icao = strip(upper(icao_type_code));
        if (!icao.empty()) c = icao;
    }
    std::string label = strip(mk + " " + mdl);
    if (c.empty() || label.empty()) return c;  // nothing to format
    return normalize_type(label, kTextChars, c);
}

}  // namespace m2
