// The curated common names keyed by ICAO type code. The compiled-in
// table comes from ../matrix/nicknames.txt; when a provider is
// installed (the device's USB-drive backend), a drive file wins per
// lookup — curation updates become file copies. Unset natively, the
// table alone answers.
#pragma once

#include <string>

namespace m2 {

// FS-first hook: return true + the name when the backend has the code.
using LabelProvider = bool (*)(const std::string& code, std::string* out);
void set_nickname_provider(LabelProvider fn);

// The curated name for a code; "" when the code has no entry.
std::string nickname_lookup(const std::string& code);

}  // namespace m2
