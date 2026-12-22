#!/usr/bin/env python3
"""soak_report.py — scan a burnin log for the 2026-12-21 garble symptoms
plus any error-class lines. Exit 1 when any symptom fires."""
import re
import sys

path = sys.argv[1] if len(sys.argv) > 1 else "burnin.log"
lines = open(path, errors="replace").read().splitlines()

# strip host timestamps
def body(l):
    return l[18:] if len(l) > 18 and l[5:7] == "-" and l[2:4] == "-" else l

issues = []

# 1. the incident shape: a relay record whose message carries fragments
#    of another Arduino log record (only the pump's own shape is legal)
for i, l in enumerate(lines):
    b = body(l)
    if "[esp:uart]" in b:
        # count prefix occurrences: >1 = glued budget-cut emissions
        if b.count("[esp:uart]") > 1:
            issues.append((i + 1, "glued relay emissions", b[:120]))
        # ARDUHAL-era shape leaking through = old fw or parse fallthrough
        if re.search(r"\[\w+\.cpp:\d+\]", b):
            issues.append((i + 1, "arduino-shape fragment", b[:120]))
        # uppercase structural fragments (the display-garble signature)
        if re.search(r"(PICK HEX|AND_PUBLISH|\[FETCH\]|\[TRACK\])", b):
            issues.append((i + 1, "uppercase fragment", b[:120]))

# 2. glued local lines (missing-newline class)
for i, l in enumerate(lines):
    b = body(l)
    if re.search(r"rssi=-\d+disp:", b) or re.search(r"\d disp:.*slot=\d+hb ", b):
        issues.append((i + 1, "glued hb/disp", b[:120]))

# 3. display guard firings
for i, l in enumerate(lines):
    if "dirty fields" in body(l):
        issues.append((i + 1, "sanitize fired", body(l)[:140]))

# 4. error-class lines
for i, l in enumerate(lines):
    b = body(l)
    if re.search(r"^(== port lost|== )", b) and "attached" not in b:
        issues.append((i + 1, "usb drop", b[:100]))
    if "TRUNCATED" in b or "JUNK-HEAD" in b:
        issues.append((i + 1, "fetch anomaly", b[:120]))
    if "lines lost" in b:
        issues.append((i + 1, "link log gap", b[:100]))
    if re.search(r"esp=(DOWN|NOT_TL|INCOMPAT|TOO_OLD)", b):
        issues.append((i + 1, "link gate", b[:100]))
    if re.search(r"state=(HTTP|NOWIFI)", b):
        issues.append((i + 1, "state", b[:100]))
    if re.search(r"ladder:", b):
        issues.append((i + 1, "ladder", b[:100]))
    if re.search(r"\bE \w+:", b) and "fail on 0" not in b:
        issues.append((i + 1, "esp error", b[:120]))
    if "bridge:" in b or "FS Error" in b:
        issues.append((i + 1, "bridge/fs", b[:100]))

# 5. reboots: hb t= going backwards (device reset)
last_t = 0
for i, l in enumerate(lines):
    m = re.search(r"hb t=(\d+)s", body(l))
    if m:
        t = int(m.group(1))
        if t + 10 < last_t:
            issues.append((i + 1, "reboot (hb t=%d -> %d)" % (last_t, t), body(l)[:80]))
        last_t = t

# summary
hb = sum(1 for l in lines if "hb t=" in l)
fetch_ok = re.findall(r"fetch=(\d+)/(\d+)", "\n".join(lines))
fok = sum(int(a) for a, _ in fetch_ok)
ffail = sum(int(b) for _, b in fetch_ok)
print("lines=%d hb=%d fetch_ok=%d fetch_fail=%d issues=%d" %
      (len(lines), hb, fok, ffail, len(issues)))
for ln, kind, txt in issues:
    print("L%d %-22s %s" % (ln, kind, txt))
sys.exit(1 if issues else 0)
