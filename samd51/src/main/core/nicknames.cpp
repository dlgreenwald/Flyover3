// nicknames.cpp — the curated common names keyed by ICAO type code.
// The compiled-in table comes from ../matrix/nicknames.txt (generated
// by tools/gen_data.py). When a provider is installed (the device's
// USB-drive backend), the drive file wins per lookup — the CP read
// nicknames.txt per lookup (_nicknames in layout.py); same pattern,
// SRAM no longer scarce. Curation updates = file copies, no rebuild.
#include "nicknames.h"

#include "../generated/tables.h"

namespace m2 {

namespace {

LabelProvider g_provider = nullptr;

int nickname_n() {
    return (int)(sizeof(kNicknameData) / sizeof(kNicknameData[0]));
}

}  // namespace

void set_nickname_provider(LabelProvider fn) { g_provider = fn; }

std::string nickname_lookup(const std::string& code) {
    std::string want = strip(upper(code));
    if (want.empty()) return "";
    std::string name;
    if (g_provider && g_provider(want, &name) && !strip(name).empty())
        return strip(name);
    for (int i = 0; i < nickname_n(); ++i)
        if (want == kNicknameData[i].code) return kNicknameData[i].label;
    return "";
}

}  // namespace m2
