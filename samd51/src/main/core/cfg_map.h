// cfg_map.h — settings.json values → tl_cfg packer (pure logic).
//
// matrix3 maps the provisioned settings to the ESP's config blob
// exactly per SPEC §3.1/§8.3. Pure C++17: host-testable, no Arduino
// headers. The caller computes crc32(tl_cfg) itself with tl_crc32 —
// here we also expose a helper so the mapping and its CRC travel
// together.
#pragma once
#include <stdint.h>

#include "tb_link/link.h"
#include "crc32.h"
#include "core/settings.h"

namespace tlm {

// Pack the settings view into a versioned tl_cfg (zero-fills every
// field the settings file cannot express: flags/routes/on-ground,
// watch_cs, alt floors — 0/0 per §3.1).
void build_cfg(const m2::Settings& s, tl_cfg* out);

// The identity CRC the M4 compares against STATUS.cfg_crc.
uint32_t cfg_crc(const tl_cfg& c);

// Clamp helpers used by build_cfg (exposed for the tests).
int32_t latlon_e5(double deg);
uint16_t range_clamp(double nm, int lo, int hi);

}  // namespace tlm
