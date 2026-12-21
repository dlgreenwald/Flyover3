// cfg.h — CFG_SET (0x10) validation + normalization, SPEC §8.3. Pure
// (host-testable); the NVS store lives in device/cfg_store.
#pragma once

#include "common.h"
#include "crc32.h"
#include "link.h"

namespace m3 {

// Validate + normalize a received CFG_SET payload.
//
//   returns  0: applied cleanly, *out normalized
//   returns  1: applied with adjustments (ack "adjusted" bit0)
//   returns -1: unknown tl_cfg.version (caller answers ERR_CFG_VER)
//
// Normalizations (documented, each sets the adjusted bit):
//   max_range_nm 0 -> 250; min_interval_s 0 -> 30; daily_budget 0 -> 500;
//   range_nm clamped into 1..250 (0 -> 1);
//   poll_s clamped to max(poll_s, min_interval_s), 0 -> min_interval_s
//   (the ESP may only LENGTHEN the interval, never shorten it);
//   key_len capped at 40, wifi_ssid_len at 32, wifi_pass_len at 64
//   (with the overflow region zeroed in the stored copy);
//   watch_cs / country forced NUL-terminated.
int cfg_validate(const tl_cfg* in, tl_cfg* out, uint8_t* ack_flags);

// CRC32 over the received 180-byte blob. STATUS.cfg_crc and
// CFG_ACK.applied_crc carry THIS value — the CRC of what the M4 sent —
// so an ESP-side normalization can never make the M4 re-send its
// config forever. The normalized copy is what the ESP RUNS.
uint32_t cfg_crc_of(const tl_cfg* blob);

}  // namespace m3
