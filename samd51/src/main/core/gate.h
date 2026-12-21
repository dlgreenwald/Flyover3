// gate.h — the compatibility gate (SPEC §10), pure logic.
//
// Three separate questions, three separate fields — never collapsed:
//   can we talk?    proto_major/minor   -> hard stop
//   what can it do? caps                -> degrade
//   which build?    build_id/fw_semver  -> cosmetic only
#pragma once
#include <stdint.h>

#include "tb_link/link.h"

namespace tlm {

// Classify a HELLO_RESP (already seq-validated by the caller per the
// §5 collision rule). 0xFF frames that failed the seq/status check
// never reach here — the caller treats them as framing garbage.
tl_link_state gate_hello(const tl_hello_resp& h);

// Are the data operations (CFG_SET / TRACK_GET / TRACK_REFRESH)
// allowed under the current gate? Only OK and TOO_OLD pass —
// INCOMPATIBLE and NOT_TL refuse at the link layer (§10).
bool gate_allows_data(tl_link_state st);

// Cap bits the M4's features want, reported as a human-readable nag
// (degrade: each feature individually no-ops without its cap).
// Returns a static string describing the FIRST missing capability,
// or nullptr when nothing required is missing.
const char* gate_missing_cap(uint32_t caps);

// true when the STATUS poll's identity disagrees with the cached
// HELLO (the ESP rebooted into a different image).
bool gate_rehello_needed(const tl_hello_resp& cached,
                         const tl_status_resp& st);

}  // namespace tlm
