// tables.cpp: hand-maintained. The rarity/specials blobs were
// dropped: that scoring moved to the ESP32 (SPEC D10). The .inc files are
// included INSIDE namespace m2: the arrays are defined there with
// external linkage (extern const), matching the tables.h
// declarations.
#include "tables.h"

namespace m2 {

#include "type_labels.inc"

#include "nicknames.inc"

#include "icon_specs.inc"

}  // namespace m2
