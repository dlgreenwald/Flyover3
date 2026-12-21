#!/usr/bin/env python3
"""PlatformIO pre-build hook: regenerate common/version.h from VERSION.

Thin wrapper around matrix3/scripts/gen_version.py (the single source
of the build identity, §10) so both matrix3 envs see the same major.
Runs inside SCons exec() — no __file__ — so derive paths from $PROJECT_DIR.
"""
Import("env")

import os
import shutil
import sys

PROJ = env.subst("$PROJECT_DIR")            # .../matrix3/samd51
MATRIX3 = os.path.abspath(os.path.join(PROJ, ".."))
scripts = os.path.join(MATRIX3, "scripts")
if scripts not in sys.path:
    sys.path.insert(0, scripts)
import gen_version  # noqa: E402

gen_version.main()

# Copy the shared tb_link C sources into src/_gen so the firmware links
# them (PIO only compiles src/). Same pattern as matrix3/esp32.
dst = os.path.join(PROJ, "src", "_gen", "tb_link")
os.makedirs(dst, exist_ok=True)
for name in ("link.c", "crc32.c"):
    src = os.path.join(MATRIX3, "common", "tb_link", name)
    d = os.path.join(dst, name)
    if not os.path.exists(d) or (
        os.path.getmtime(src) > os.path.getmtime(d)
        and open(src).read() != open(d).read()
    ):
        shutil.copy2(src, d)
        print("copied %s" % name)
