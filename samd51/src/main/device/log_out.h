// log_out.h — logging OUT of the ESP, two transports (SPEC §13).
//
//   UART relay: ESP UART0 TX -> M4 Serial2 -> USB CDC, line-assembled,
//               "[esp:uart]"-prefixed, one small chunk per loop pass.
//   Link sink:  LOG_DATA records drained by the link master, printed
//               "[esp:link +<ts> <lvl>]" with gap markers.
//
// Output gate (§13): Serial.dtr() checked before every write; a
// zero-length write is a DROP and is NEVER retried; ~256 bytes per
// pass budget. availableForWrite() is a constant on this core — never
// consulted.
#pragma once
#include <stdint.h>

#include "tb_link/link.h"

namespace tlm {

void log_out_begin();          // Serial2 for the relay

// budget bookkeeping: the caller opens/closes each loop pass
void log_out_pass_begin();

// UART relay: drain a bounded chunk of Serial2, emit complete lines.
void uart_poll();

// Link sink (called from the TlMaster hooks).
void link_log_rec(uint16_t seq, uint32_t ts_ms, uint8_t level,
                  const char* tag, uint8_t tag_len, const char* msg,
                  uint8_t msg_len);
void link_log_gap(uint16_t a, uint16_t b, uint16_t lost);
void link_banner(const tl_hello_resp& h);

}  // namespace tlm
