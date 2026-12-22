// icons.h — port of matrix/icons.py + the generated icon tables.
//
// Each spec: {"w","h","rows","palette"} with '.' = palette[0]
// (transparent). PLANE/HOME/the hand-drawn BY_CODE are in-code data;
// the favicon-generated airline marks come from the generated table
// (matrix2/tools/gen_data.py converts matrix/icons/<CODE> — the CP
// device read them as per-lookup files; resident data is fine here:
// SRAM is not the constraint it was on the Python heap).
#pragma once

#include <string>

#include "common.h"

namespace m2 {

// in-code specs (matrix/icons.py, positional-normalized)
const IconSpec& icon_plane();
const IconSpec& icon_home();
// ICAO code -> line-1 icon; "" -> None (the slot stays empty).
const IconSpec* builtin_by_code(const std::string& code);

// Regional/subcontractor operators fly in a mainline's brand (GoJet
// wears Delta's widget). Only single-partner operators are listed.
std::string subcontractor_mainline(const std::string& code);

// Logo for an operator ICAO code, or nullptr when the slot stays
// empty. Resolution order: the subcontractor's mainline, then the
// generated table (disk-equivalent), then the hand-drawn BY_CODE.
// With a provider installed (the device's USB-drive backend), the
// drive's icons/<CODE> wins at its tier — curation updates become
// file copies, no rebuild. Military branches (USAF/USN/USMC/ARMY/USCG)
// are codes in the same generated table.
const IconSpec* airline_icon(const std::string& code);

// FS-first hooks. IconProvider fills a caller-owned buffer (rows +
// palette) and returns a spec pointing INTO that buffer, valid until
// the next provider call (single-threaded: the renderer consumes the
// spec in the same pass). The CP icon file format carries over:
// "WxH:hex,hex,...:row;row;row" with '.' = palette[0].
constexpr int kIconBufCap = 16 * 16;
struct IconBuf {
    IconSpec spec;      // palette lives here — the renderer reads spec
    char rows[kIconBufCap];
};
using IconProvider = bool (*)(const std::string& code, IconBuf* out);
void set_icon_provider(IconProvider fn);

// Trace hook: "ICON <code> <tier>" per resolution, one per compose
// pass. Device installs it (Log/CDC); unset = silent (host tests).
using IconTrace = void (*)(const char* msg);
void set_icon_trace(IconTrace fn);

// the generated favicon table (src/generated/icon_specs.h)
const IconSpec* generated_icon(const std::string& code);

}  // namespace m2
