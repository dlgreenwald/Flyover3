#!/usr/bin/env python3
"""merge_bin.py — build merged.bin for the host-streamed flashing path
(SPEC §14): bootloader @0x1000, partition table @0x8000, app @0x10000,
padded from offset 0 so the M4 bridge can write it with
`esptool --before no-reset --after no-reset write-flash 0 <merged.bin>`.

Usage:
  python3 scripts/merge_bin.py [--env esp32] [--out PATH]

Locates the build outputs under .pio/build/<env>/ and esptool from the
PlatformIO toolchain (tool-esptoolpy) or PATH.
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

OFFSETS = [
    (0x1000, "bootloader.bin"),
    (0x8000, "partitions.bin"),
    (0x10000, "firmware.bin"),
]


def find_build_dir(env_name):
    base = os.path.join(ROOT, ".pio", "build")
    if env_name:
        d = os.path.join(base, env_name)
        if os.path.isdir(d):
            return d
        sys.exit("no build dir for env %r (run pio run first)" % env_name)
    for d in sorted(glob.glob(os.path.join(base, "*"))):
        if all(os.path.exists(os.path.join(d, f)) for _, f in OFFSETS):
            return d
    sys.exit("no complete build under %s (run pio run first)" % base)


def find_esptool():
    cand = shutil.which("esptool.py")
    if cand:
        return [sys.executable, cand]
    for p in glob.glob(os.path.expanduser(
            "~/.platformio/packages/tool-esptoolpy*/esptool.py")):
        return [sys.executable, p]
    return [sys.executable, "-m", "esptool"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--env", default="esp32")
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    build = find_build_dir(args.env)
    out = args.out or os.path.join(build, "merged.bin")

    pairs = []
    for off, name in OFFSETS:
        f = os.path.join(build, name)
        if not os.path.exists(f):
            sys.exit("missing %s" % f)
        pairs += ["0x%04X" % off, f]

    cmd = find_esptool() + [
        "--chip", "esp32",
        "merge_bin", "-o", out,
        "--format", "raw",
        "--flash_mode", "dio",
        "--flash_freq", "40m",
        "--flash_size", "4MB",
    ] + pairs
    print(" ".join(cmd))
    subprocess.run(cmd, check=True)
    size = os.path.getsize(out)
    print("wrote %s (%d bytes)" % (out, size))


if __name__ == "__main__":
    main()
