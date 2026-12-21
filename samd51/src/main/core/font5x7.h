// font5x7.h — port of matrix/font5x7.py (the emulator's font).
//
// The CP device used terminalio; matrix2 renders with the classic
// GLCD 5x7 glyphs at a 6px advance — the exact font the host emulator
// renders with, so the layout math (kCharW=6, kTextChars=8) holds
// unchanged. Glyph shapes may differ subtly from terminalio's.
#pragma once

#include <cstdint>

namespace m2 {

// 7 rows x 5 columns, LSB = leftmost; bit set = lit.
// Returns the glyph for an ASCII byte, or a blank glyph when unknown.
void font5x7_glyph(uint8_t c, uint8_t rows_out[7]);

}  // namespace m2
