#!/usr/bin/env python3
"""burnin_monitor.py — attach to the MatrixPortal M4's USB CDC and append
every line, timestamped, to a burn-in log (matrix3 soak workflow).

The device prints a 5-second heartbeat (`hb t=… esp=OK wifi=2 state=…`) and
ESP log lines (`[esp:uart] …`). This monitor re-opens the port if it drops
(flash sessions, cable swaps) and never blocks on it.

Usage:
    python3 scripts/burnin_monitor.py [--port /dev/ttyACM0] [--log burnin.log]

Requires pyserial. Stop with Ctrl-C; the log is line-buffered so it is
always complete on disk.
"""
import argparse
import time

import serial


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--log", default="burnin.log")
    args = ap.parse_args()

    out = open(args.log, "a", buffering=1)  # line-buffered
    s = None
    print(f"monitor attached: port={args.port} log={args.log}", flush=True)
    while True:
        if s is None:
            try:
                s = serial.Serial(args.port, args.baud, timeout=1)
                out.write(f"== attached {time.strftime('%m-%d %H:%M:%S')}\n")
            except Exception:
                time.sleep(0.5)
                continue
        try:
            d = s.read(4096)
            if d:
                ts = time.strftime("%m-%d %H:%M:%S")
                for line in d.decode(errors="replace").replace("\r", "").split("\n"):
                    if line.strip():
                        out.write(f"{ts} {line}\n")
        except Exception as e:
            out.write(f"== port lost ({e}); re-opening\n")
            s = None


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
