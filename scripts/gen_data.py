#!/usr/bin/env python3
"""Generate the Flyover3 C++ data tables from the host-side sources.

Sources (all read-only references — never written):
  data/types/<CODE>          -> generated/type_labels.inc
  data/nicknames.txt         -> generated/nicknames.inc
  data/icons/<CODE>.bmp      -> generated/icon_specs.inc
  scripts/icons_builtin.py   -> generated/icon_specs.inc
                                (builtin PLANE/HOME + BY_CODE)

data/ is the data home for the type labels, nicknames and the
favicon BMPs; the hand-drawn builtin icons (icons_builtin.py, ported
from matrix) live beside this script and are imported from it.

Output shape (consumed by src/main/core/{typecache,nicknames,icons}.cpp
via generated/tables.h/.cpp — both hand-maintained in Flyover3: the
rarity/specials blobs moved to the ESP32 and are NOT emitted here):

  extern const CodeLabel kTypeData[];
  extern const CodeLabel kNicknameData[];
  extern const IconEntry kIconData[];   // [0,kIconBuiltinN) builtin block
  extern const int kIconBuiltinN;

Run:  /usr/bin/python3 -I gen_data.py   (from scripts/, or anywhere)
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, ".."))
DATA = os.path.join(REPO, "data")
OUT = os.path.normpath(os.path.join(REPO, "samd51", "src", "main", "generated"))
ICONS = os.path.join(DATA, "icons")

sys.path.insert(0, HERE)   # icons_builtin lives beside this script


def esc(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


# ---------------------------------------------------------------- types ---
def read_types():
    table = []
    for code in sorted(os.listdir(os.path.join(DATA, "types"))):
        with open(os.path.join(DATA, "types", code), "rb") as f:
            label = f.read().decode("ascii", "replace").strip()
        if label:
            table.append((code, label))
    return table


def read_nicknames():
    table = []
    with open(os.path.join(DATA, "nicknames.txt"),
              encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or ":" not in line:
                continue
            k, v = line.split(":", 1)
            code, name = k.strip(), v.strip()
            if code and name and len(code) <= 4:
                table.append((code, name))
    return table


# ---------------------------------------------------------------- icons ---
CHARS = "*#ABCDEFGHIJKLMNOPQRSTUVWXYZ"


def normalize_rows(rows, palette):
    """Validate the positional convention ('.'=0, '*'=1, '#'=2,
    'A'..'Z'=3..28) and pass the rows through unchanged.

    Both sources are already positional: the builtin specs are
    _normalize'd at import in icons_builtin.py, and read_bmp_icon
    emits rows whose chars index the BMP palette positionally. The old
    first-appearance remap (the icons.py rule for hand-drawn LABEL
    chars) scrambles already-positional rows -- it is what broke the
    icon colors after the BMP migration. Fail loudly instead.
    """
    out = []
    for row in rows:
        for ch in row:
            if ch != "." and ch not in CHARS:
                raise ValueError(f"non-positional row char {ch!r}")
        out.append(row)
    return out


def read_bmp_icon(path):
    """Parse an 8-bit indexed BMP (gen_airline_icons.py's output):
    BITMAPINFOHEADER, palette BGRx, bottom-up rows, 4-byte stride.
    Returns (w, h, palette-ints, rows-as-positional-text) with index
    0 = '.', 1 = '*', 2 = '#', 3+ = 'A'... — already in the positional
    convention, so normalize_rows passes it through unchanged."""
    with open(path, "rb") as f:
        b = f.read()
    if b[:2] != b"BM":
        raise ValueError("not a BMP")
    off_bits = struct.unpack_from("<I", b, 10)[0]
    bisize, w, h, planes, bpp, comp, dsize, _, _, nclr, _ = \
        struct.unpack_from("<IiiHHIIiiII", b, 14)
    if bpp != 8 or comp != 0 or w > 64 or h > 64 or h < 0:
        raise ValueError(f"unsupported BMP {bpp}b {w}x{h}")
    nclr = nclr or 256
    palette = []
    for i in range(nclr):
        bb, gg, rr, _ = struct.unpack_from("<BBBB", b, 54 + 4 * i)
        palette.append((rr << 16) | (gg << 8) | bb)
    stride = (w + 3) & ~3
    reverse = {0: ".", 1: "*", 2: "#"}
    for i in range(3, 29):
        reverse[i] = CHARS[i - 1]   # 3->'A', 4->'B'...
    rows = []
    for fy in range(h - 1, -1, -1):     # BMP rows are bottom-up
        base = off_bits + fy * stride
        rows.append("".join(reverse[b[base + x]] for x in range(w)))
    return w, h, palette, rows


def read_disk_icons():
    entries = []
    for name in sorted(os.listdir(ICONS)):
        if not name.endswith(".bmp"):
            continue
        code = name[:-4]
        path = os.path.join(ICONS, name)
        try:
            w, h, palette, rows = read_bmp_icon(path)
        except ValueError as e:
            print(f"  skip malformed icon BMP: {path}: {e}")
            continue
        entries.append((code, w, h, palette, rows))
    return entries


def read_builtin_icons():
    import icons_builtin as m2icons  # beside this script

    out = []
    out.append(("__PLANE", m2icons.PLANE["w"], m2icons.PLANE["h"],
                m2icons.PLANE["palette"], m2icons.PLANE["rows"]))
    out.append(("__HOME", m2icons.HOME["w"], m2icons.HOME["h"],
                m2icons.HOME["palette"], m2icons.HOME["rows"]))
    for code, spec in m2icons.BY_CODE.items():
        out.append((code, spec["w"], spec["h"], spec["palette"],
                    spec["rows"]))
    return out


def emit(name, table, cols, suffix, comment):
    path = os.path.join(OUT, name)
    with open(path, "w") as f:
        f.write("// generated by scripts/gen_data.py — do not edit\n")
        f.write(f"// {comment}\n\n")
        f.write(suffix["pre"])
        for row in table:
            f.write(suffix["row"](row))
        f.write(suffix["post"](table))
    return len(table)


def patch_tables_h(types_n, nicks_n, specs_n):
    """Keep the hand-maintained tables.h array sizes in step with the
    generated counts. Only the bracketed sizes are rewritten in place;
    everything else in the header is untouched. Fails loudly when a
    declaration is missing so a drifted header cannot compile stale."""
    sizes = {"kTypeData": types_n, "kNicknameData": nicks_n,
             "kIconData": specs_n}
    path = os.path.join(OUT, "tables.h")
    with open(path, "r") as f:
        text = f.read()
    patched = []
    for name, n in sizes.items():
        m = re.search(rf"extern const \w+ {name}\[(\d+)\]", text)
        if m is None:
            sys.exit(f"tables.h: no sized extern declaration for {name}")
        old = int(m.group(1))
        if old != n:
            text = text[:m.start(1)] + str(n) + text[m.end(1):]
            patched.append(f"{name}[{old}] -> [{n}]")
    if patched:
        with open(path, "w") as f:
            f.write(text)
        print(f"tables.h: patched " + ", ".join(patched))


def main():
    os.makedirs(OUT, exist_ok=True)

    # ---- type labels ----
    types = read_types()
    with open(os.path.join(OUT, "type_labels.inc"), "w") as f:
        f.write("// generated by scripts/gen_data.py — do not edit\n")
        f.write(f"// ICAO type -> display label ({len(types)} entries),\n")
        f.write("// source data/types/<CODE> (labels capped at 24)\n")
        f.write("// INCLUDED INSIDE namespace m2 (tables.cpp)\n")
        f.write("extern const CodeLabel kTypeData[] = {\n")
        for code, label in types:
            f.write(f'    {{"{code}", "{esc(label[:24])}"}},\n')
        f.write("};\n")
    print(f"type_labels.inc: {len(types)} entries")

    # ---- nicknames ----
    nicks = read_nicknames()
    with open(os.path.join(OUT, "nicknames.inc"), "w") as f:
        f.write("// generated by scripts/gen_data.py — do not edit\n")
        f.write(f"// ICAO type -> curated common name ({len(nicks)} entries),\n")
        f.write("// source data/nicknames.txt (the USER's curation)\n")
        f.write("// INCLUDED INSIDE namespace m2 (tables.cpp)\n")
        f.write("extern const CodeLabel kNicknameData[] = {\n")
        for code, name in nicks:
            f.write(f'    {{"{code}", "{esc(name)}"}},\n')
        f.write("};\n")
    print(f"nicknames.inc: {len(nicks)} entries")

    # ---- icons ----
    disk = read_disk_icons()
    builtin = read_builtin_icons()
    specs = builtin + disk
    builtin_n = len(builtin)
    with open(os.path.join(OUT, "icon_specs.inc"), "w") as f:
        f.write("// generated by scripts/gen_data.py — do not edit\n")
        f.write(f"// {len(specs)} icon specs: the first kIconBuiltinN = the")
        f.write(" builtin block\n// (__PLANE/__HOME + hand-drawn BY_CODE),")
        f.write(" the rest the favicon\n// BMPs (data/icons/<CODE>.bmp).")
        f.write(" INCLUDED INSIDE\n// namespace m2 (tables.cpp)\n")
        # symbol names are INDEXED: the same code can appear in both the
        # builtin block and the disk set (DAL/UAL/AAL/SWA) — name-based
        # symbols would collide.
        for i, (name, w, h, palette, rows) in enumerate(specs):
            flat = "".join(normalize_rows(rows, palette))
            assert len(flat) == w * h, (name, len(flat), w * h)
            pal = ", ".join(
                f"{{{(p >> 16) & 0xFF},{(p >> 8) & 0xFF},{p & 0xFF}}}"
                for p in palette)
            ident = f"i{i}"
            f.write(f'static const char kRows_{ident}[] = "{esc(flat)}";  '
                    f'// {name}\n')
            f.write(f"static const RGB kPal_{ident}[] = {{{pal}}};\n")
            # the palette is PASSED to the IconSpec ctor: the 4-arg form
            # zeroes it (all-black icons observed on device, 2026-12-18)
            f.write(f"static const IconSpec kSpec_{ident} = {{{w}, {h}, "
                    f"kRows_{ident}, {len(palette)}, kPal_{ident}}};\n")
        f.write("extern const IconEntry kIconData[] = {\n")
        for i, (name, w, h, palette, rows) in enumerate(specs):
            f.write(f'    {{"{name}", kSpec_i{i}}},\n')
        f.write("};\n")
        f.write(f"extern const int kIconBuiltinN = {builtin_n};\n")
    print(f"icon_specs.inc: {len(specs)} specs "
          f"({builtin_n} builtin + {len(disk)} from disk)")

    # tables.h: keep the sized extern declarations in step (tables.cpp
    # and the rarity/specials blobs stay hand-maintained in Flyover3 —
    # rarity moved to the ESP32, SPEC D10 — do NOT generate them here).
    patch_tables_h(len(types), len(nicks), len(specs))


if __name__ == "__main__":
    main()
