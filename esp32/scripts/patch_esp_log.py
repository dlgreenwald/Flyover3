#!/usr/bin/env python3
"""patch_esp_log.py — framework patch for -DUSE_ESP_IDF_LOG (matrix3).

With USE_ESP_IDF_LOG, esp32-hal-log.h's log_x macros reference `TAG`
in the caller's TU. App TUs #define it; core and library sources
(WiFiGeneric.cpp & friends) call log_x with no TAG in scope and fail
to compile. This adds a guarded default at the top of the header, so
a TU that never names a tag logs under "ARDUINO".

Idempotent (marker-guarded). Run by esp32 prebuild; safe standalone:
    python3 -I esp32/scripts/patch_esp_log.py
"""
import glob
import os
import sys

MARKER = "matrix3 patch: default TAG for USE_ESP_IDF_LOG"
PATCH = (
    "\n// " + MARKER + " (esp32/scripts/patch_esp_log.py)\n"
    "#if defined(USE_ESP_IDF_LOG) && !defined(TAG)\n"
    '#define TAG "ARDUINO"\n'
    "#endif\n"
)

home = os.environ.get("PLATFORMIO_HOME_DIR",
                      os.path.expanduser("~/.platformio"))
targets = glob.glob(os.path.join(home, "packages",
                                 "framework-arduinoespressif32*",
                                 "cores", "esp32", "esp32-hal-log.h"))
if not targets:
    sys.exit("esp32-hal-log.h not found — run pio once, then this script")

patched = 0
for path in targets:
    with open(path) as f:
        text = f.read()
    if MARKER in text:
        continue
    anchor = "#define __ARDUHAL_LOG_H__\n"
    if anchor not in text:
        sys.exit("%s: no include-guard anchor — header layout changed" % path)
    with open(path, "w") as f:
        f.write(text.replace(anchor, anchor + PATCH, 1))
    print("patched %s" % path)
    patched += 1
if not patched:
    print("already patched")
