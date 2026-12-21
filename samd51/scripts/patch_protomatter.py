#!/usr/bin/env python3
"""Strip Protomatter's TinyUSB library dependency (matrix3 port of
matrix2/scripts/patch_protomatter.py — see matrix3/samd51/platformio.ini).

The Adafruit SAMD core BUNDLES its own TinyUSB stack (platform.txt's
build.usb_flags puts it on the include path). A second standalone
Adafruit TinyUSB Library — which Protomatter's registry package declares
as a dependency, so PIO auto-installs it — collides with it. This
removes just that one declared dependency from the INSTALLED Protomatter
copy's library.properties. Idempotent.

Run after any .pio/libdeps wipe:
    python3 -I scripts/patch_protomatter.py
"""
from pathlib import Path

LIBDEPS = Path(__file__).resolve().parent.parent / ".pio" / "libdeps"
TARGET = ", Adafruit TinyUSB Library"

if not LIBDEPS.is_dir():
    raise SystemExit("no .pio/libdeps — run pio once, then this script")

for env_dir in sorted(LIBDEPS.iterdir()):
    props = env_dir / "Adafruit Protomatter" / "library.properties"
    if not props.is_file():
        continue
    text = props.read_text()
    if TARGET not in text:
        print(f"{props}: already patched")
        continue
    props.write_text(text.replace(TARGET, ""))
    print(f"{props}: removed 'Adafruit TinyUSB Library' from depends")

for env_dir in sorted(LIBDEPS.iterdir()):
    stale = env_dir / "Adafruit TinyUSB Library"
    if stale.is_dir():
        print(f"note: stale {stale} — delete it (PIO will not reinstall)")
