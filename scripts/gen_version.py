#!/usr/bin/env python3
"""Generate common/version.h from VERSION. Run pre-build (both envs' extra_scripts)."""
import datetime, os, sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def main():
    with open(os.path.join(root, "VERSION")) as f:
        ver = f.read().strip()
    parts = ver.split(".")
    if len(parts) != 3:
        sys.exit("VERSION must be semver x.y.z")
    major, minor, patch = (int(p) for p in parts)
    seq = int(os.environ.get("TL_BUILD_SEQ", "0"))
    today = datetime.date.today()
    build_id = (today.year * 10000 + today.month * 100 + today.day) * 100 + seq
    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", str(int(datetime.datetime.now().timestamp()))))
    out = os.path.join(root, "common", "version.h")
    with open(out, "w") as f:
        f.write(f"""/* GENERATED from VERSION by scripts/gen_version.py — do not edit. */
#pragma once
#define TL_PROTO_MAJOR        1
#define TL_PROTO_MINOR        1
#define TL_PROTO_MIN_ESP_MINOR 0
#define TL_M4_VERSION         "{ver}"
#define TL_ESP_VERSION        "{ver}"
#define TL_ESP_BUILD_ID_EXPECTED {build_id}u
#define TL_COMPILE_EPOCH      {epoch}u
""")
    print(f"generated {out} ({ver}, build_id {build_id})")

if __name__ == "__main__":
    main()
