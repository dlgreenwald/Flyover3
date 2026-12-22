# Flyover3 — MatrixPortal M4 ADS-B Tracker

![Demo displaying a rotating marquee of the plane type, and icon for the carrier, various flight stats and a progress display for the flight](https://raw.githubusercontent.com/dlgreenwald/Flyover3/main/img/Flyover3.gif)

A flyover aircraft tracker for the Adafruit **MatrixPortal M4** driving a
64×32 RGB HUB75 panel. Two firmware images, one board: the **M4** renders the
display and owns settings/USB; the onboard **ESP32** owns the network —
it fetches, parses, filters and ranks [adsb.lol](https://adsb.lol) traffic
over TLS and publishes a "current best aircraft" snapshot to the M4 over a
custom SPI link.

This is the third architecture of the project (`matrix/` ran it all in
CircuitPython on the ESP32 co-processor; `matrix2/` ported it to C++ and hit
firmware instability). matrix3 splits the responsibilities cleanly between
the two chips so each can be built, flashed and debugged independently.

## Features

- **Flyover display** — one screen: state banner, callsign, route
  (`KCLT>KDAB`), type/reg, range/altitude/heading, progress bar and ETA,
  with a freshness dim.
- **Nine display states** — `TRACKING`, `NOROUTE`, `STALE`, `SEARCH`,
  `QUOTA`, `AUTH`, `NOWIFI`, `HTTP`, `NONE` — each rendered by the M4 from a
  sentinel-protected snapshot (unknown altitude/speed/ETA are never shown
  as 0).
- **Deterministic target selection** — nearest usable airborne traffic,
  route-confirmed flights ranked first, weighted by rarity/type and
  proximity, with hysteresis so the display doesn't churn between targets.
- **Identity carry-forward** — per-field memo: a later "thin" feed record
  can't erase a known type or callsign. If the feed supplies no type at
  all, the tail number is displayed instead.
- **Quota-aware polling** — self-throttles against the API's
  `x-ratelimit-*` headers when they're exposed, against its own local
  counter otherwise, and always lands at the window reset (UTC midnight).
  Honors `Retry-After` on 429s.
- **Keyless mode** — works without an API key (anonymous per-IP quota,
  ~500 req/day).
- **Live status pages** — UP button toggles tracker ⇄ status; the status
  view alternates a firmware/link panel and a counters panel every 5 s.
- **DOWN button = TRACK_REFRESH** — requests an out-of-band fetch; the ESP
  may decline per quota policy.
- **5 s USB heartbeat** (`hb t=… esp=OK wifi=2 state=TRACK q=498 …`) for
  at-a-glance health in any serial terminal.
- **Structured ESP logging** — every ESP log line reaches the USB console
  (UART relay), plus framed log records over the link for loss accounting.
- **One-cable flashing** — the M4 flashes the ESP32 itself through an
  app-side USB↔UART bridge; no buttons, no extra wiring.

## How it works (30 seconds)

```mermaid
flowchart TB
    PC["Host PC<br/>(VS Code / pio / esptool)"] --"USB CDC"--> M4
    subgraph M4["SAMD51 (M4) — display + settings"]
        R["Renderer<br/>64×32 HUB75"] --- L["Link master<br/>+ reset ladder"]
        S["Settings<br/>(flash-backed)"] --> L
    end
    subgraph ESP["ESP32 — network + data"]
        SL["Link slave<br/>(SPI, ISR, IRAM)"] --> F["Fetcher<br/>fetch→parse→rank→compose"]
        Q["Quota pacer"] --> F
    end
    L --"SPI 4128 B frames"--> SL
    F --"HTTPS (TLS by SNI)"--> API["adsb.lol v2 API"]
    L --"log relay"--> PC
```

The M4 polls `STATUS` (~250 ms) and `TRACK_GET` (~1 Hz) over SPI; the ESP
fetches on its own clock and swaps an atomic double-buffered snapshot, so
no network work ever happens inside a link transaction.

## What you need

| Item | Notes |
|---|---|
| Adafruit MatrixPortal M4 | The ESP32-WROOM-32E is already on it |
| 64×32 RGB HUB75 panel | Plugs into the onboard sockets |
| USB-C cable | Data-capable (not charge-only) — this is the only connection |
| Computer with USB | Linux / macOS / Windows |

No wiring, no certs, no soldering. WiFi credentials and your location are
configured after first flash by editing a settings file on the USB drive
the M4 exposes.

## Getting started (novice path)

### 1. Install VS Code + PlatformIO

1. Install [Visual Studio Code](https://code.visualstudio.com/).
2. In VS Code's Extensions panel, search for and install
   **PlatformIO IDE**. Let it finish its core setup.
3. PlatformIO will auto-download toolchains the first time you build
   (needs network, a few minutes, once).

Prefer the terminal? `pip install platformio` gives you `pio` directly and
works everywhere below too.

### 2. Get the code

```bash
git clone https://github.com/dlgreenwald/Flyover3.git
cd Flyover3
```

### 3. Build everything

```bash
./build.sh
```

Runs the host link-protocol tests, builds both firmwares, and produces the
flashing image. Expect `matrix3 build: ALL PASSED`.

In VS Code instead: open the `matrix3` folder, then use the PlatformIO
**Project Tasks** → each of `samd51` and `esp32` is its own PIO project.

### 4. Flash the M4

```bash
cd samd51
pio run -e main -t upload
```

PlatformIO triggers the M4's bootloader by a 1200-baud USB touch — you
never press buttons. (If it ever wedges, double-tap the reset button and
upload again; see Troubleshooting.)

### 5. Flash the ESP32 (through the M4)

```bash
cd ..
python3 -I samd51/scripts/flashboth.py --port /dev/ttyACM0
```

This script does the whole dance:

1. Uploads the M4 image (skippable with `--skip-m4` if already current).
2. Waits for the M4's USB re-enumeration.
3. The **running M4 app** watches the USB port for the ESP32 boot ROM's
   SYNC frame, holds the ESP32 in download mode (it owns the reset and
   GPIO0 straps), and bridges USB ↔ Serial2.
4. `esptool` streams `merged.bin` (bootloader + partition table + app,
   built by `esp32/scripts/merge_bin.py`) straight through to the ESP32.
5. Verifies by watching the console for the ESP's banner:
   `adsb-tracker <ver> (<build>) proto M.m`.

Ports: Linux `/dev/ttyACM0`, macOS `/dev/tty.usbmodem*`, Windows `COMn`.
Requires Python 3 with the serial deps that PlatformIO already installed
(`flashboth.py` locates `esptool` from the PlatformIO toolchain).

### 6. Configure location + WiFi

After the first boot the M4 exposes its settings as files over USB
(the `CIRCUITPY`-style drive). Open **`settings.json`** in any editor and
set:

| Key | Meaning |
|---|---|
| `LAT`, `LON` | Your position (decimal degrees) |
| `RADIUS_NM` | Display radius (10–250 nm) |
| `MAX_RADIUS_NM` | Widening cap for empty skies (10–250 nm) |
| `BUDGET` | Assumed daily quota (0 = auto). Keyless: leave 0/500. With an API key: set it to your key's daily tier |
| `MIN_INTERVAL` | Floor on poll interval, seconds |
| `WIFI_SSID`, `WIFI_PASSWORD` | Your WiFi |
| `API_KEY` | adsb.lol key (optional — keyless works) |
| `COUNTRY` | Tail-number registry hint (e.g. `US`) |
| `DEBUG_BAR` | Diagnostics overlay toggle |

Save the file and it applies live — no reflash needed. (The M4 clears the
filesystem cache on host writes so your edit is picked up.)

### 7. Verify

Plug the port into a serial terminal (`pio device monitor` in the VS Code
terminal works) and watch for the 5-second heartbeat:

```
hb t=64s esp=OK wifi=2 state=TRACK q=498 pn=86 fetch=12/0 http=0 rssi=-54
```

- `esp=OK` — the link is up (other values: the link gate is degraded)
- `wifi=2` — associated and has IP
- `state=TRACK` — tracking a target (`NOROUTE` is normal for GA traffic)
- `q=`/`pn=` — quota remaining / seconds to next poll
- `fetch=ok/fail`, `rssi`

On the panel itself: press **UP** to see the two status pages
(firmware/link panel, counters panel); press **DOWN** to force a refresh.
The tracker view shows the state banner, callsign, route, progress and ETA
for the current target.

## Easy mode: browser-based flashing (Chrome / WebSerial)

The M4's flashing bridge behaves exactly like
`esptool --before no-reset --after no-reset` — the reset policy browser
flashers need — and the M4 image uploads through the native USB bootloader
that 1200-baud touch or a double-tap-restart drives. That makes both chips
flashable from a Chrome-based browser flasher over
[WebSerial](https://developer.mozilla.org/docs/Web/API/Web_Serial_API)
with **no tools installed at all**:

1. Host the artifacts somewhere over HTTPS (e.g. a GitHub release):
   `esp32/.pio/build/esp32/merged.bin` for the ESP32, and for the M4
   either use `pio run -e main -t upload` from any machine with
   PlatformIO (the verified path) or convert
   `samd51/.pio/build/main/firmware.bin` to a UF2 image (`uf2conv.py`,
   base 0x2000) for a browserless drag-drop onto the bootloader drive.
2. For the ESP32: open a WebSerial ESP flasher (e.g.
   [EspWebTools](https://esphome.github.io/esp-web-tools/)) pointing at a
   manifest like:

   ```json
   {
     "name": "matrix3 ESP32",
     "version": "0.3.0",
     "files": [
       { "chipFamily": "esp32", "parts": [{ "path": "merged.bin", "offset": 0 }] }
     ],
     "check": false
   }
   ```

   The browser sends the ROM SYNC frame, the running M4 app bridges it to
   the ESP32, and the flash proceeds end-to-end through the one USB cable.

**Status:** the desktop path (`flashboth.py`) is verified on hardware. The
browser path follows the same wire behavior but has not been
browser-tested yet; treat the manifest above as a starting point and fall
back to `flashboth.py` if your flasher resets the port differently.

## Troubleshooting

| Symptom | Fix |
|---|---|
| Upload fails, no port appears | Different cable (data-capable), different USB port; double-tap the board's reset button |
| SAM-BA upload wedge (bootloader won't sync) | Power-cycle, use a different port/cable, retry; see `scripts/usbrecover.sh` |
| `esp=DOWN` in heartbeat | The ESP isn't answering — the M4's reset ladder pulses its EN line automatically; if it persists after a minute, reflash the ESP |
| `state=NOWIFI` | Check `WIFI_SSID`/`WIFI_PASSWORD` on the settings drive |
| `state=QUOTA` | Normal — the quota window is exhausted; `pn=` shows when the next poll lands |
| `state=AUTH` | The API key is bad or revoked — clear `API_KEY` (keyless works) |
| `NOT_TL` / `INCOMPAT` in heartbeat | The two chips are running mismatched link versions — reflash both with `flashboth.py` |

## Repository layout

```
├── build.sh                 One command: host tests + both firmware builds
├── VERSION                  Single source of version truth
├── SPEC.md                  Interface specification (the design document)
├── ARCHITECTURE.md          Detailed architecture with diagrams
├── HANDOFF.md               Working state / resume notes
├── common/
│   ├── version.h            Generated from VERSION (pre-build)
│   └── tb_link/             Framing + CRC32, shared C sources, host tests
├── samd51/                  M4 firmware (PlatformIO)
│   ├── platformio.ini       envs: main (app), passthrough (recovery bridge)
│   ├── src/main/
│   │   ├── main.cpp         Master loop, buttons, heartbeat, bridge glue
│   │   ├── core/            Settings, cfg_map, track state, compose, renderer
│   │   └── device/          Link client, log relay, panel driver, qspi settings
│   ├── scripts/             flashboth.py, patch_protomatter.py, prebuild_version.py
│   └── test/                Native host test suites (Unity-style checks)
├── esp32/                   ESP32 firmware (PlatformIO, Arduino)
│   ├── platformio.ini       env: esp32 (esp32dev, 4 MB, huge_app)
│   ├── src/                 fetcher.cpp (pipeline), link_task.cpp (SPI slave),
│   │                        core/ (http, roster, pick, compose, quota, ...)
│   ├── scripts/             merge_bin.py, prebuild.py
│   └── test/                run_tests.sh + native suites
└── scripts/                 gen_version.py, usbrecover.sh
```

## Parked ideas (recorded, not built)

Features on the record with a feasible path, deliberately not implemented
in this pass:

- **QSPI-blob self-flash of the ESP32** — the host drops a gzipped
  `merged.bin` (~645 KB deflated) onto the settings drive; the M4 detects
  a `build_id` mismatch via `HELLO` (already implemented) and self-flashes
  the ESP through Serial2 with an in-app esp-serial-flasher port,
  verifying by MD5. Fits comfortably beside settings + type labels on the
  2 MB QSPI. Not embeddable in the M4 app itself (blob alone is ~3.3× the
  M4's ~301 KB spare flash, and it would force an M4 reflash for every ESP
  release). Requires an updater task, in-progress/`FLASH_FAILED` display
  states, and the host-streamed bridge as the repair path.
- **Watched tail numbers** — the `tl_cfg.watch_cs` field and the picker's
  top "special hit" tier (preferred tail outranks distance) are already in
  the spec and the code; the missing piece is a settings-file key and UI
  to manage a list, so a specific aircraft is tracked whenever it is in
  range.

## Further reading

- **`SPEC.md`** — the link/interface specification: framing, message
  registry, payload layouts, status codes, compatibility gate, flashing
  procedure, and the design-decision log (D-entries).
- **`ARCHITECTURE.md`** — the deep dive: components, task layout, data
  flows, state machines, the reset ladder and the flash bridge, with
  diagrams.
- **`HANDOFF.md`** — current working state and how to resume work.
