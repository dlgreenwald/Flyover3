// typecache.h — port of matrix/typecache.py: "B738" -> "Boeing 737NG 823".
//
// The generated table (generated/type_labels.h) replaces the CP
// per-file reads: the type designator -> display label mapping is
// immutable, so it compiles in. An unknown code falls back to
// layout.normalize_type (the derivation, for unexpected codes only).
// Labels are capped at 24 chars at generation time (long labels hung
// the CP renderer; the cap carries over).
#pragma once

#include <string>

#include "common.h"

namespace m2 {

// Display label for an ICAO type code; "" when unknown. The table
// holds the DISPLAY-READY form (derivation baked at generation).
// With a provider installed (the device's USB-drive backend), the
// drive's types/<CODE> wins per lookup — curation updates become
// file copies, no rebuild. Unset natively, the table alone answers.
std::string typecache_get(const std::string& code);

// FS-first hook: return true + the label when the backend has it.
using LabelProvider = bool (*)(const std::string& code, std::string* out);
void set_type_label_provider(LabelProvider fn);

// Format an unknown type's label from its hexdb record fields.
// PURE: no memo, no state — the caller keeps only the displayed
// aircraft's label (a growing memo was a leak-shaped cost on the CP).
std::string typecache_resolve(const std::string& code,
                              const std::string& maker,
                              const std::string& model,
                              const std::string& icao_type_code = "");

}  // namespace m2
