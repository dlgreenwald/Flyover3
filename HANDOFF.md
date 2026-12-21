# matrix3 HANDOFF — state after bench bring-up (2026-12-21)

## What this is

Dual-chip custom firmware for the MatrixPortal M4 (SAMD51 master + ESP32-WROOM-32E
slave), replacing matrix2's monolithic M4-with-WiFiNINA-co-processor design. The
interface contract is SPEC.md (v1.2 — read §0's decision log first; it carries the
bench lessons). Both chips run the working tracker: the device fetches, picks and
tracks aircraft, and the panel renders them.

## State: WORKING, soak in progress

Verified on the bench device (both chips flashed via this repo's own flow):

- Link: HELLO/CFG/STATUS/TRACK/LOG over the 4128-byte SPI link, gate OK, stable.
- Settings: matrix2's old QSPI drive was reused (NOT reformatted — it had matrix2's
  `.populated` marker). Its settings.json (with the real adsb.lol key) is live and
  applies via CFG_SET; a settings.json edit applies within ~15 s without a reboot.
- Fetch pipeline: keyed adsb.lol polls `st=200`, quota pacer (BUDGET=500),
  widening, picker + hysteresis, route chain, identity carry-forward.
- Flashing: `flashboth.py` (M4 upload, then the ESP image through the running
  app's bridge — no reflash dance). The bridge exits cleanly and re-arms the link.

## Gotchas paid for (details in SPEC.md §0 D15/D16)

- **Stale-image deployments**: always verify `merged.bin` is newer than the sources
  (mtime) before flashing — one soak ran an hour on a pre-fix image because of this.
- The arduino core's `WiFiClient` EBADF-on-close noise cannot be suppressed at
  runtime (compile-time `CORE_DEBUG_LEVEL` gate); the M4 relay drops that exact line.
- PlatformIO `build_src_filter` globs: `*` crosses directories; explicit single-file
  patterns matched unreliably in one PIO version — the M4 entry lives at
  `src/main/main.cpp` and passthrough selects whole files.
- Stop the burnin monitor (`o2ctl services stop burnin`) or any serial reader before
  flashing — competing readers break SAM-BA and steal loader bytes.

## Parked polish (non-blocking)

- `wifi_state` enum: 1 (associating) is never published (only 0/2).
- Pick lines can truncate under the relay's per-pass byte budget.
- flashboth's verify window may print "no banner yet" before the link re-arms.
- TLS is `setInsecure()` — **accepted risk** (user decision 2026-12-21, SPEC
  §17): no CA pinning, same posture as matrix/ and matrix2. Swap to a pinned
  CA only if the threat model changes.
- `M4Fw`/`EspFw` agent reports (transcripts in history://) list deferred bring-up
  checks: READY timing, `setHandshakeTimeout` presence.

## Soak accounting convention (user rule)

A soak window resets on any error-caused reboot. 1200-baud-touch uploads and
bridge flashes are deliberate, not errors. The burnin monitor
(`o2ctl services list` → burnin) logs to `burnin.log` (gitignored) and notifies on
error-class lines; host-side USB drops ("port lost") are the bench's flaky cable,
not device errors.

## Layout

```
common/tb_link/    shared framing (host-tested: ./build.sh runs everything)
samd51/            M4: env main (+ passthrough recovery), display + drive + link
esp32/             ESP: fetch pipeline + SPI slave, merge_bin.py
SPEC.md            the interface contract (v1.2)
```
