// gate.cpp — the compatibility gate (SPEC §10), pure logic.
#include "gate.h"

#include <string.h>

namespace tlm {

static bool has_cap(uint32_t caps, int bit) { return ((caps >> bit) & 1u) != 0; }

tl_link_state gate_hello(const tl_hello_resp& h) {
    // Can we talk? proto_major mismatch is a hard stop: a struct
    // shifted by two bytes renders confident nonsense (§10).
    if (h.proto_major != TL_PROTO_MAJOR) return TL_LINK_INCOMPATIBLE;
    // Too old? The peer's minor is below the minimum this M4 image
    // was built against. (With the current MIN_ESP_MINOR = 0 the
    // comparison is vacuous — kept for the generated header's sake.)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
    if (h.proto_minor < (uint16_t)TL_PROTO_MIN_ESP_MINOR)
        return TL_LINK_TOO_OLD;
#pragma GCC diagnostic pop
    // proto ok: what it can do is degrade-only, never a stop.
    return TL_LINK_OK;
}

bool gate_allows_data(tl_link_state st) {
    return st == TL_LINK_OK || st == TL_LINK_TOO_OLD;
}

const char* gate_missing_cap(uint32_t caps) {
    if (!has_cap(caps, 3)) return "LOG";
    if (!has_cap(caps, 2)) return "TRACK_REFRESH";
    if (!has_cap(caps, 1)) return "ROUTES";
    if (!has_cap(caps, 0)) return "QUOTA";
    if (!has_cap(caps, 4)) return "CARRIER";
    return nullptr;
}

bool gate_rehello_needed(const tl_hello_resp& cached,
                         const tl_status_resp& st) {
    // Two integers that catch "the ESP rebooted into a different
    // image" (§10): the STATUS poll's identity against the cached
    // HELLO. (STATUS.uptime_s going backwards is the reboot tell —
    // the caller checks it against its own history.)
    return st.proto_major != cached.proto_major ||
           st.build_id != cached.build_id;
}

}  // namespace tlm
