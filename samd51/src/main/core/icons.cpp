// icons.cpp — port of matrix/icons.py + the generated icon table.
//
// The hand-drawn specs (PLANE/HOME/BY_CODE) and the favicon-generated
// marks live in one generated table (generated/icon_specs.inc): the
// first kIconBuiltinN entries are the builtin block (__PLANE, __HOME,
// then the hand-drawn BY_CODE), the sorted disk set follows. The
// disk-equivalent generated block starts after the builtin block, so
// generated_icon skips it — on the CP, _spec_from_disk always won over
// BY_CODE, and the generated DAL/UAL/AAL/SWA favicons differ from the
// hand-drawn art.
#include "icons.h"

#include "../generated/tables.h"

namespace m2 {

namespace {

IconProvider g_provider = nullptr;

constexpr int kIconBuiltinBegin = 2;   // after __PLANE/__HOME
// kIconBuiltinN is a runtime constant (extern const in the generated
// header), so the block boundary is computed at static-init time
const int kIconGeneratedBegin = kIconBuiltinBegin + kIconBuiltinN;

int icon_n() { return (int)(sizeof(kIconData) / sizeof(kIconData[0])); }

const IconSpec* scan(int begin, int end, const std::string& code) {
    if (code.empty()) return nullptr;
    for (int i = begin; i < end; ++i)
        if (code == kIconData[i].code) return &kIconData[i].spec;
    return nullptr;
}

struct Mainline {
    const char* code;
    const char* mainline;
};

// matrix/icons.py SUBCONTRACTOR_MAINLINE, verbatim
constexpr Mainline kSubcontractor[] = {
    {"GJS", "DAL"},   // GoJet -> Delta Connection
    {"EDV", "DAL"},   // Endeavor Air -> Delta Connection
    {"JZA", "ACA"},   // Jazz -> Air Canada Express
    {"CLH", "DLH"},   // Lufthansa CityLine
    {"KLC", "KLM"},   // KLM Cityhopper
    {"JIA", "AAL"},   // PSA -> American Eagle
    {"ENY", "AAL"},   // Envoy -> American Eagle
    {"PDT", "AAL"},   // Piedmont -> American Eagle
    {"ASH", "AAL"},   // Mesa -> American Eagle
    {"QXE", "ASA"},   // Horizon -> Alaska Horizon
};

constexpr int kSubcontractorN =
    (int)(sizeof(kSubcontractor) / sizeof(kSubcontractor[0]));

}  // namespace

const IconSpec& icon_plane() { return kIconData[0].spec; }

const IconSpec& icon_home() { return kIconData[1].spec; }

const IconSpec* builtin_by_code(const std::string& code) {
    return scan(kIconBuiltinBegin, kIconBuiltinBegin + kIconBuiltinN, code);
}

std::string subcontractor_mainline(const std::string& code) {
    for (int i = 0; i < kSubcontractorN; ++i)
        if (code == kSubcontractor[i].code) return kSubcontractor[i].mainline;
    return "";
}

const IconSpec* generated_icon(const std::string& code) {
    return scan(kIconGeneratedBegin, icon_n(), code);
}

// FS-first tier: the drive's icons/<CODE> wins over the tables when a
// provider is installed (the buffer is static: valid until the next
// provider call — the renderer consumes the spec in the same pass).
namespace {
IconBuf g_icon_buf;
bool provided(const std::string& code, const IconSpec** out) {
    if (!g_provider) return false;
    if (g_provider(code, &g_icon_buf)) {
        *out = &g_icon_buf.spec;
        return true;
    }
    return false;
}
}  // namespace

const IconSpec* airline_icon(const std::string& code) {
    std::string c = upper(strip(code));
    std::string mainline = subcontractor_mainline(c);
    if (!mainline.empty()) {  // GoJet wears Delta's widget
        const IconSpec* icon = nullptr;
        if (provided(mainline, &icon)) {
            printf("ICON %s <- drive\n", mainline.c_str());
            return icon;
        }
        icon = generated_icon(mainline);
        if (icon) {
            printf("ICON %s <- table\n", mainline.c_str());
            return icon;
        }
        icon = builtin_by_code(mainline);
        if (icon) {
            printf("ICON %s <- builtin\n", mainline.c_str());
            return icon;
        }
        printf("ICON %s MISSING\n", mainline.c_str());
        return nullptr;
    }
    const IconSpec* icon = nullptr;
    if (provided(c, &icon)) {
        printf("ICON %s <- drive\n", c.c_str());
        return icon;
    }
    if ((icon = generated_icon(c))) {
        printf("ICON %s <- table\n", c.c_str());
        return icon;
    }
    printf("ICON %s MISSING\n", c.c_str());
    return builtin_by_code(c);
}

void set_icon_provider(IconProvider fn) { g_provider = fn; }

}  // namespace m2
