"""Pixel art for the matrix display: pure data, host-testable.

Each icon: {"w", "h", "rows": [strings], "palette": [hex, ...]}.
Row characters index the palette; '.' is always palette[0], which the
renderer maps to transparent. Airline marks are drawn on transparent
backgrounds -- a solid 16x16 block overwhelms a 64x32 matrix. Airline
lookups key on ICAO codes; private or unknown operators leave the line-1
slot empty by design.
"""

BLACK = 0x000000
NAVY = 0x001489          # Delta-ish blue (kept for future use)
BLUE = 0x0033a0          # United-ish blue
RED = 0xd0021b
ORANGE = 0xf9b612        # Southwest-ish warm
WHITE = 0x808080
GREY = 0x8a8a8a

# Positional palette convention (shared with gen_airline_icons.py):
# '.' = palette[0] = transparent; the remaining art chars map to palette
# slots in "*#ABC..." order. _normalize rewrites hand-drawn specs (whose
# art chars are arbitrary labels ordered like their palette) into that
# convention, so every spec renders identically on device and emulator.
_CHARS = "*#ABCDEFGHIJKLMNOPQRSTUVWXYZ"


def _normalize(spec):
    seen, rows = {}, []
    for row in spec["rows"]:
        out = []
        for ch in row:
            if ch == ".":
                out.append(".")
            else:
                if ch not in seen:
                    seen[ch] = _CHARS[len(seen)]
                out.append(seen[ch])
        rows.append("".join(out))
    # dict-unpacking spread ({**spec, ...}) is not in CircuitPython's
    # compiler; build the merged spec explicitly.
    norm = dict(spec)
    norm["rows"] = rows
    return norm

# Right-facing top-view plane, 10x10. Generated from the Material Icons
# "flight" glyph (U+E539) rotated 90 degrees and threshold-downsampled.
PLANE = {
    "w": 10, "h": 10, "palette": [BLACK, WHITE],
    "rows": [
        "...#......",
        "...##.....",
        "....##....",
        "#...##....",
        "##########",
        "##########",
        "#...##....",
        "....##....",
        "...##.....",
        "...#......",
    ],
}

HOME = {
    "w": 10, "h": 10, "palette": [BLACK, WHITE],
    "rows": [
        "....##....",
        "...####...",
        "..######..",
        ".########.",
        "##########",
        ".########.",
        ".##....##.",
        ".##.##.##.",
        ".########.",
        "..........",
    ],
}

_GENERIC = {
    "w": 16, "h": 16, "palette": [BLACK, WHITE],
    "rows": [
        "................",
        ".......WW.......",
        ".......WW.......",
        "......WWWW......",
        "......WWWW......",
        ".....WWWWWW.....",
        "..W..WWWWWW..W..",
        ".WWW.WWWWWW.WWW.",
        "..WWWWWWWWWWWW..",
        ".....WWWWWW.....",
        ".....WWWWWW.....",
        "......WWWW......",
        "......WWWW......",
        ".......WW.......",
        ".......WW.......",
        "................",
    ],
}

_DELTA = {
    "w": 16, "h": 16, "palette": [BLACK, RED],
    "rows": [
        "................",
        "................",
        ".........R......",
        ".........RR.....",
        ".........RRR....",
        "........RRRR....",
        "........RRRRR...",
        ".......RRRRRR...",
        ".......RRRRRRR..",
        "......RRRRRRRR..",
        "......RRRRRRRR..",
        ".....RRRRRRRRR..",
        ".....RRRRRRRRRR.",
        "....RRRRRRRRRRR.",
        "....RRRRRRRRRR..",
        "................",
    ],
}

_UNITED = {
    "w": 16, "h": 16, "palette": [BLACK, BLUE],
    "rows": [
        "................",
        "....BBBBBBBB....",
        "....BBBBBBBB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BB....BB....",
        "....BBBBBBBB....",
        ".....BBBBBB.....",
        "................",
        "................",
        "................",
    ],
}

_AMERICAN = {
    "w": 16, "h": 16, "palette": [BLACK, RED, BLUE],
    "rows": [
        "................",
        "..........RRRR..",
        ".........RRRRR..",
        "........RRRRRR..",
        ".......RRRRRRR..",
        "......RRRRRR....",
        ".....RRRRRR.....",
        "....RRRRRR......",
        "...RRRRRR.......",
        "...BBBBBB.......",
        "....BBBBBB......",
        ".....BBBBBB.....",
        "......BBBBB.....",
        ".......BBBB.....",
        "........BBB.....",
        "................",
    ],
}

_SOUTHWEST = {
    "w": 16, "h": 16, "palette": [BLACK, RED],
    "rows": [
        "................",
        "................",
        "...RRR....RRR...",
        "..RRRRR..RRRRR..",
        ".RRRRRRRRRRRRR..",
        ".RRRRRRRRRRRRR..",
        ".RRRRRRRRRRRRR..",
        "..RRRRRRRRRRR...",
        "...RRRRRRRRR....",
        "....RRRRRRR.....",
        ".....RRRRR......",
        "......RRR.......",
        ".......R........",
        "................",
        "................",
        "................",
    ],
}

# ICAO code -> line-1 icon; unknown/private -> None (slot stays empty)
BY_CODE = {
    "DAL": _DELTA,
    "UAL": _UNITED,
    "AAL": _AMERICAN,
    "SWA": _SOUTHWEST,
}

# hand-drawn art uses label chars; normalize to the positional convention
PLANE = _normalize(PLANE)
HOME = _normalize(HOME)
BY_CODE = {code: _normalize(spec) for code, spec in BY_CODE.items()}

# Flyover3 home for the hand-drawn builtin icons, beside the scripts
# that consume them (gen_data.py compiles this into the generated icon
# table). The favicon BMPs live in data/icons/<CODE>.bmp, written by
# gen_airline_icons.py. The device-side disk lookup and
# SUBCONTRACTOR_MAINLINE from matrix's icons.py are ported verbatim to
# samd51/src/main/core/icons.cpp.
