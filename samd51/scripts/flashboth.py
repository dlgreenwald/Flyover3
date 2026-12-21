#!/usr/bin/env python3
"""flashboth.py — one command to flash BOTH chips (SPEC §14, D6).

1. Upload the M4 image (PlatformIO, 1200-baud touch, no buttons).
2. Wait for the M4's CDC re-enumeration.
3. Stream the ESP32 merged image through the RUNNING M4 APP'S BRIDGE:
   the app watches the CDC for the ROM loader SYNC frame, holds the
   ESP in download mode and pipes USB <-> Serial2 — so esptool talks
   straight to the ESP through the M4:
     esptool --before no-reset --after no-reset --baud 921600 \\
             write-flash <offset> <merged.bin>
4. Verify: watch the CDC log for the ESP's banner
   ("adsb-tracker <ver> (<build>) proto M.m").

The merged image comes from matrix3/esp32 (esp32/scripts/merge_bin.py;
bootloader + partition table + app at their flash offsets).

Usage:
  flashboth.py [--merged PATH] [--env main] [--port PORT] [--offset 0]
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)              # matrix3/samd51
MAT3 = os.path.dirname(ROOT)              # matrix3


def ports_now():
    try:
        from serial.tools import list_ports
    except ImportError:
        sys.exit("pyserial required (pip install pyserial)")
    return {p.device for p in list_ports.comports()}


def find_merged(args):
    if args.merged:
        return args.merged
    # the esp32 build output, newest match wins (literal .pio — python
    # glob skips dot-directories under wildcards)
    cands = sorted(
        glob.glob(os.path.join(MAT3, "esp32", ".pio", "build", "*",
                               "merged.bin")),
        key=os.path.getmtime, reverse=True)
    if not cands:
        sys.exit("merged.bin not found — build matrix3/esp32 first "
                 "(esp32/scripts/merge_bin.py) or pass --merged")
    return cands[0]


def pick_port(before, prefer):
    if prefer:
        return prefer
    for _ in range(100):                  # ~20 s for the re-enumeration
        new = ports_now() - before
        if new:
            return sorted(new)[0]
        time.sleep(0.2)
    # nothing new: reuse any port that vanished and came back / or any
    existing = ports_now()
    if existing:
        return sorted(existing)[0]
    sys.exit("no serial port found after M4 upload")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--merged", default=None)
    ap.add_argument("--env", default="main")
    ap.add_argument("--port", default=None,
                    help="M4 CDC port (default: auto-detect)")
    ap.add_argument("--offset", default="0",
                    help="flash offset for the merged image (default 0)")
    ap.add_argument("--skip-m4", action="store_true",
                    help="skip the M4 upload (ESP image only)")
    args = ap.parse_args()

    merged = find_merged(args)
    print(f"merged image: {merged}")

    before = ports_now()
    if not args.skip_m4:
        print(f"[1/3] uploading M4 (env {args.env}) ...")
        subprocess.run(
            ["pio", "run", "-e", args.env, "-t", "upload"],
            cwd=ROOT, check=True)
    else:
        print("[1/3] skipping M4 upload")

    print("[2/3] waiting for CDC re-enumeration ...")
    port = pick_port(before, args.port)
    print(f"      M4 CDC port: {port}")
    time.sleep(1.0)                       # let the app boot to Running

    print("[3/3] pushing the ESP image through the app's bridge ...")
    esptool = (["esptool.py"] if shutil.which("esptool.py") else ["esptool"])
    cmd = esptool + [
        "--chip", "esp32",
        "--port", port,
        "--before", "no-reset",
        "--after", "no-reset",
        "--baud", "115200",   # ROM boot baud; proven through this bridge
                              # (matrix2 transport-audit §9) — the bridge's
                              # baud-following raises it via CHANGE_BAUDRATE
        "write-flash", args.offset, merged,
    ]
    print("      " + " ".join(cmd))
    subprocess.run(cmd, check=True)

    print("done. Verifying via the CDC log (45 s: bridge silence-out + re-HELLO) ...")
    try:
        import serial
        # the bridge exit resets both chips: the port drops, then the
        # app re-enumerates — wait it out instead of giving up
        s = None
        deadline = time.time() + 45
        while s is None and time.time() < deadline:
            try:
                s = serial.Serial(port, 115200, timeout=1)
            except (OSError, serial.SerialException):
                time.sleep(0.5)
        if s is not None:
            seen = b""
            while time.time() < deadline:
                seen += s.read(256)
                line = None
                if b"adsb-tracker" in seen:
                    line = seen.split(b"adsb-tracker")[1][:80]
                    print("ESP banner: adsb-tracker"
                          + line.decode(errors="replace"))
                    break
            else:
                print("no banner yet — the link HELLO may need a few "
                      "seconds; open the port and check")
            s.close()
    except Exception as e:                # noqa: BLE001 — best-effort check
        print(f"(verification read failed: {e})")
    print("flashboth complete.")


if __name__ == "__main__":
    main()
