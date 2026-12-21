# matrix3 Architecture

Detailed architecture of the MatrixPortal M4 dual-chip ADS-B tracker.
The interface contract lives in `SPEC.md` (framing bytes, payload layouts,
status codes, the type registry and the design-decision log); this document
explains how each side implements its half and how the pieces interact.

Companion documents: `README.md` (build/flash for users), `HANDOFF.md`
(working state), `SPEC.md` (interface + D-entries referenced throughout).

## 1. Component overview

One board, two firmwares, one link. The split is chosen so that every
capability lives on the chip that can host it: the M4 has the panel, USB
and 2 MB of settings flash; the ESP32 has the radio and TLS.

```mermaid
flowchart TB
    subgraph host["Host PC"]
        TOOLS["pio / esptool /<br/>serial monitor"]
    end
    subgraph m4["SAMD51J19 (M4) — Arduino C++"]
        LOOP["main loop<br/>(cooperative, 1 txn/pass)"]
        LM["Link master<br/>tb_link + reset ladder"]
        CFG["cfg_map<br/>settings → tl_cfg"]
        TS["track_state<br/>+ type/tail fallback"]
        COMP["compose + renderer<br/>HUB75, scroll, dwell"]
        RELAY["log relay<br/>UART assembler"]
        BRIDGE["flash bridge<br/>USB↔Serial2"]
        SETTINGS["settings store<br/>SdFat, cache-cleared"]
    end
    subgraph esp["ESP32-WROOM-32E — Arduino (IDF under)"]
        LST["link_task<br/>SPI slave, ISR in IRAM"]
        FETCH["fetcher task<br/>core 0"]
        HTTP["http client<br/>gzip + TLS/SNI"]
        ROSTER["roster<br/>parse + whitelist"]
        PICK["pick<br/>usable → ranked → hysteresis"]
        CMP["compose<br/>→ double buffer"]
        QUOTA["quota pacer<br/>headers + local counter"]
        LOGP["log ring + pump<br/>UART0 + link sink"]
        NVS["cfg blob<br/>NVS"]
    end
    API["adsb.lol v2 API<br/>/point/<lat>/<lon>/<r>"]
    TOOLS --"USB CDC 115200"--> LOOP
    LOOP --> LM & TS & COMP & RELAY & BRIDGE
    LM --"SPI 4128 B frames"--> LST
    SETTINGS --> CFG --> LM
    LM --> TS --> COMP
    RELAY --> TOOLS
    LST --"requests/responses"--> FETCH
    FETCH --> ROSTER --> PICK --> CMP
    FETCH --> HTTP --> API
    QUOTA --> FETCH
    CMP --"snapshot"--> LST
    LOGP --> LST
    LOGP --"UART0"--> RELAY
    FETCH --> NVS
    BRIDGE --"Serial2"--> LST
```

**The core idea.** The M4 never talks to the network and the ESP32 never
talks to the panel. The M4's whole model of the world is one 160-byte
snapshot (`TRACK_DATA`) plus a 60-byte status record; the ESP32's whole
model of the user is one 68-byte config blob. That separation is what makes
each firmware independently buildable, flashable and testable.

## 2. Hardware baseline

| | SAMD51J19 (M4) | ESP32-WROOM-32E |
|---|---|---|
| Flash | 512 KB (app at 0x4000) | 4 MB in-module |
| RAM | 192 KB | ~300 KB usable, no PSRAM |
| USB | native CDC/HID/UF2 | none |
| Panel | HUB75 on PB00-PB15 | — |
| Storage | 2 MB QSPI (SdFat) — settings + types cache | NVS only |
| Clocks | SNTP via ESP (link), own monotonic | SNTP-epoch aligned |

Link wiring (fixed, no mux): SPI mode 0 @ 8 MHz — SCK 34/18, MOSI 36/14,
MISO 35/23, CS 33/5 (active low); READY 31 (input, pulldown) ← GPIO33
(inverted vs. NINA firmware: high = response loaded); ESP EN ← 30, ESP
GPIO0 strap ← 29; debug UART Serial2 27/28 ↔ UART0.

## 3. The link

### 3.1 Transaction model

Every SPI transaction is exactly **4128 bytes** in both directions (4 KB
payload + framing; a multiple of 4 for the ESP32 slave DMA). The ESP's
TX must be preloaded before CS falls, so **responses trail requests by one
transaction** — the M4 always sends a pipeline request whose only job is
to carry home the previous response:

```mermaid
sequenceDiagram
    participant M as M4 link master
    participant E as ESP link slave
    Note over M,E: txn N
    M->>E: REQ(seq=s) e.g. STATUS
    E-->>M: RESP(seq=s-1) (stale copy, discarded)
    Note over M,E: txn N+1 (~250 ms later, one txn per loop pass)
    M->>E: NOP(seq=s+1)
    E-->>M: RESP(seq=s) ← the STATUS response
```

A transaction is ≈ 4.1 ms of wire time. `STATUS` every 250 ms,
`TRACK_GET` ≈ 1 Hz, `LOG_GET` only when `STATUS.log_pending > 0`. On the
M4, `link_xfer()` is the only function that touches SPI and the only place
that waits (READY high ≤ 50 ms — 1000 ms when the ESP is decoding on
demand — transfer, READY low 2 ms; on timeout: count, return, never loop).

### 3.2 Framing

Each 4128-byte transfer is a frame: `'T','L'`, type (response = request |
0x80), status, u16 seq (master's, echoed), u16 payload length, payload,
CRC32 over the header+payload, zero-padded. Bad magic/length →
`ERR_FRAMING`; CRC mismatch → `ERR_CRC`; an unreadable header answers
`type=0xFF, status=ERR_FRAMING, seq=0xFFFF`. All-zero and all-0xFF
transfers fail the magic check, so a dead slave is detectable without a
timeout. The framing/CRC code lives in `common/tb_link/` (shared C, tested
on the host) and is used verbatim by both firmwares.

### 3.3 Requests (from SPEC §7)

`NOP` (filler), `STATUS` (telemetry in, ESP state out), `CFG_SET` →
`CFG_ACK` (config blob + applied CRC), `TRACK_GET` → `TRACK_DATA` (the
160-byte snapshot), `TRACK_REFRESH` (button-forced fetch, ESP may decline),
`LOG_GET` → `LOG_DATA` (framed log records), `HELLO` → `HELLO_RESP`
(identity, layout frozen). Data-producing failures are **status codes, not
payload bytes**; absence inside data is **sentinels, not zeros**.

## 4. Bring-up and the compatibility gate

```mermaid
sequenceDiagram
    participant M as M4
    participant E as ESP32
    M->>E: HELLO (0x7F)
    E-->>M: HELLO_RESP (proto M.m, caps, build_id, fw_semver)
    Note over M: gate = DOWN / NOT_TL / INCOMPAT / TOO_OLD / OK
    loop every 250 ms
        M->>E: STATUS (M4 telemetry)
        E-->>M: wifi, track_state, quota, log_pending, proto/build
        Note over M: STATUS.proto_major + build_id vs cached HELLO →<br/>"rebooted into a different image" check
    end
    Note over M,E: only when crc32(tl_cfg) differs from STATUS.cfg_crc
    M->>E: CFG_SET (68 B blob: version, flags, lat/lon, range, poll, key, watch)
    E->>E: validate version, persist NVS, clamp poll_s to quota
    E-->>M: CFG_ACK (applied_crc, adjusted flag)
    M->>E: TRACK_GET (copy, never blocks)
    E-->>M: TRACK_DATA (160 B snapshot)
    Note over M,E: LOG_GET only while STATUS.log_pending > 0
```

Gate rules (SPEC §10): three separate questions — *can we talk* (proto
major), *what can it do* (caps), *is this the build I shipped* (build_id,
cosmetic only). A `proto_major` mismatch makes the **link layer** refuse
`CFG_SET`/`TRACK_GET` (a struct shifted two bytes renders confident
nonsense) — but the refusal never gates the flash trigger, which travels
over USB and needs nothing from the ESP.

## 5. M4 firmware internals (`samd51/`)

### 5.1 Loop structure

The master loop is cooperative and strictly bounded: **one link
transaction per pass**, every wait inside `link_xfer()`, every timeout
finite. The hardware watchdog (~16 s) backstops the whole loop.

```mermaid
flowchart TB
    WDT[hardware watchdog ~16 s] -.backstop.- LOOP
    subgraph LOOP["one loop() pass"]
        A["link_xfer (the only wait)"] --> B["master.on_xfer<br/>dispatch STATUS/TRACK/LOG"]
        B --> C["5 s heartbeat print"]
        C --> D["buttons:<br/>UP = view toggle · DOWN = TRACK_REFRESH"]
        D --> E["render cadence:<br/>tracker frame · bar · scroll<br/>or status pages (5 s alternation)"]
    end
    RESET["reset ladder"] -.12 fail / 5 resets / 120 s.- A
```

### 5.2 Track state machine

`track_state.cpp` derives the nine display states from the snapshot so the
renderer never has to guess whether the ESP "succeeded":

```mermaid
stateDiagram-v2
    [*] --> SEARCHING: no successful fetch yet
    SEARCHING --> TRACKING: fresh data, target visible
    TRACKING --> TRACKING: same target, position update
    TRACKING --> NO_ROUTE: target has no route (normal, GA)
    TRACKING --> STALE: fetch failed or data old
    NO_ROUTE --> STALE: fetch failed
    STALE --> TRACKING: recovery
    any --> NO_WIFI: association fails
    any --> QUOTA: 429 / budget exhausted (poll_next_s shown)
    any --> AUTH: 401/403
    any --> HTTP: other upstream failure
    any --> NONE: configured, nothing in range
```

Type display: the record's ICAO type → the drive's `types/<CODE>` label
cache (seeded from matrix2's 395 label files) → the built-in table; if the
feed supplied no type at all, the **tail number** (`reg`) is displayed
(the a4fb81 case, D15). The identity carry-forward on the ESP side is
per-field (§6.4), so a later thin record cannot erase a known type.

### 5.3 Settings and cfg_map

`settings.cpp` reads/writes `settings.json` on the 2 MB QSPI SdFat
filesystem (`LAT`, `LON`, `RADIUS_NM`, `MAX_RADIUS_NM`, `BUDGET`,
`MIN_INTERVAL`, `WIFI_SSID`, `WIFI_PASSWORD`, `API_KEY`, `COUNTRY`,
`DEBUG_BAR`). Host writes clear the SdFat-side cache so edits apply live
(D6). `cfg_map.cpp` maps settings → the 68-byte `tl_cfg` blob
(bit0 routes on, bit1 on-ground off, bit2 LOG_LINK off; key copied
NOT NUL-terminated and never echoed back). The M4 sends `CFG_SET` only
when `crc32(cfg)` differs from `STATUS.cfg_crc`.

### 5.4 Failure ladder and watchdogs

```mermaid
flowchart TB
    F["link_xfer fail"] --> C12{"12 consecutive failed<br/>polls (~5-7 s)?"}
    C12 -- yes --> P1["pulse ESP EN<br/>at most once per 30 s"]
    P1 --> C5{"5 resets with<br/>no success between?"}
    C5 -- yes --> SELF["NVIC_SystemReset()"]
    C12 -- no --> OK["continue"]
    BOOT["ESP never answered<br/>since boot"] --> C120["reset at most<br/>every 120 s"]
    WDT["hardware watchdog<br/>(~16 s)"] --> CHIP["chip reset"]
```

The ladder runs entirely in `main.cpp`/link-client counters; there are no
unbounded waits anywhere on the M4.

### 5.5 Renderer

Fixed layout (single screen, no page rotation/animation/QR, fixed
brightness — D9/D10): state banner, callsign + route line, the type/reg
marquee, the data strip (`RNG`/`ALT`/`HDG`/progress/ETA), progress bar and
freshness dim. Sentinel handling is render-side: `0x7FFFFFFF` altitude,
`0xFFFF` speed/ETA, empty strings → placeholders, never zeros. Protomatter
is patched by `scripts/patch_protomatter.py` for the 64×32 MatrixPortal
pin map.

### 5.6 Log relay

`device/log_out.cpp` assembles `Serial2` bytes into lines, emits with an
`[esp:uart]` prefix, gated on `Serial.dtr()`, ≤ ~256 B/pass. A budget-cut
line is **dropped to the next newline** rather than spliced with the
following record's bytes (the FETCHER-day garble, paid on hardware).
Link-sink records print as `[esp:link +<ts> <level>]` with an explicit
`N lines lost` marker on a sequence gap; the first line on connect is the
banner `adsb-tracker <semver> (<build>) proto <M>.<m>`.

## 6. ESP32 firmware internals (`esp32/`)

### 6.1 Task layout

```mermaid
flowchart TB
    subgraph core1["Core 1 — high priority"]
        L["link_task: owns SPI<br/>no network I/O, no flash writes<br/>post_setup_cb ISR raises READY<br/>ISR in IRAM"]
    end
    subgraph core0["Core 0"]
        F["fetcher task: run_fetch →<br/>parse → roster → pick →<br/>compose → publish"]
        Q["quota pacer"]
        LP["log_pump (low prio)"]
    end
    L <--"requests + snapshot"--> F
    F --> Q
    LP --> L
    WDT["task + chip watchdogs"] -.-> F & L
```

The SPI-slave ISR must not be flash-delayed while the M4 holds a 50 ms
READY budget, hence `CONFIG_SPI_SLAVE_ISR_IN_IRAM`. The snapshot is a
**double buffer**: the fetcher builds into the back buffer and swaps
atomically; the link task only ever copies the front one, so no fetch,
TLS or parse ever happens inside a transaction.

### 6.2 Fetch pipeline

```mermaid
sequenceDiagram
    participant Q as quota pacer
    participant F as fetcher task
    participant H as http (TLS/SNI, gzip)
    participant R as roster
    participant P as pick
    participant C as compose
    participant L as link task
    Note over F: timer: next_poll (quota-adjusted) or TRACK_REFRESH
    Q->>F: allowed to fetch now?
    F->>H: GET api.adsb.lol/v2/point/lat/lon/r (+x-api-key if set)
    H->>F: 200 gzip JSON (404→empty sky · 401/403→AUTH · 429→quota)
    F->>R: streaming parse (rscan-style), whitelist fields
    R->>F: usable candidates only
    F->>P: cheap_score (prox·alt·rarity, route tier)
    P->>F: chosen target (hysteresis: no switch while visible<br/>unless challenger ~20% closer)
    F->>C: compose_track → 160 B TRACK_DATA<br/>sentinels, per-field identity memo
    C->>L: swap double buffer (atomic)
    Note over L: M4's next TRACK_GET copies the front buffer
```

Notes:
- **Decoding on demand**: the aircraft type/description fields are
  referenced-decode as needed and cached (the M4's READY wait stretches to
  1000 ms in that mode; the ESP signals it via capability).
- **404 vs empty**: a 404 is classified (sky genuinely empty) and billed
  differently from a fetch failure; the archive/counters reflect it.
- **Route chain**: the dst comes with the feed; route confirmation builds
  the top ranking tier.

### 6.3 Quota policy

```mermaid
stateDiagram-v2
    [*] --> LOCAL: default (no headers seen)
    LOCAL --> ADOPT: x-ratelimit-* present → adopt limit/remaining/reset
    ADOPT --> ADOPT: every successful fetch
    LOCAL --> PARKED: local counter exhausted<br/>or 429 with Retry-After
    ADOPT --> PARKED: remaining = 0 or 429
    PARKED --> ADOPT: reset epoch (UTC midnight / Retry-After elapsed)
```

- `BUDGET` (M4 cfg) states the assumed daily quota; `0` = auto → local
  default 500. Keyless requests are metered by the server per-IP
  (500/day); keyed requests are metered in a different server-side bucket
  that **exposes no headers**, so with a key the honest local default
  stands unless the user states the tier (D11).
- When headers are exposed (keyless), the device adopts the server's
  `x-ratelimit-remaining` and reset epoch — resets land at **UTC
  midnight**, not at local midnight (D13).
- `CFG_SET.poll_s` is a request: the ESP clamps it to
  `max(poll_s, 86400/daily_budget)` and sets `adjusted` in `CFG_ACK`.
- One immediate out-of-band fetch is permitted after a config change.
- Radius widening: the display radius widens on empty sky up to
  `MAX_RADIUS_NM` (D5); each widened cycle bills quota, so widening is
  hysteresis-gated.

### 6.4 Identity memo

The ESP keeps a per-field memo per current hex: on each publish,
known-but-supplied-as-empty fields (type, callsign) stick from the memo
rather than being overwritten wholesale; only non-empty feed values
update. A new hex resets the memo (a new aircraft must not inherit the
previous plane's type). Records with **no numeric `dst`** are rejected by
`usable()` (D16b): a dst-less record can't be placed on the range screen
and scored prox 1.0 — an airport tug's `FETCHER.` registration once won
tracking this way. This is a deliberate deviation from `matrix/pick.py`,
which mapped a missing distance to 0 nm.

### 6.5 Configuration path

`CFG_SET` carries a versioned blob (`TL_CFG_VER`). Unknown versions are
rejected with `ERR_CFG_VER`; the blob persists in NVS with its version so
the ESP reboots with the same config. `poll_s` and the API key are the two
fields the ESP treats operationally; the key is never echoed, never
logged.

## 7. Logging — two transports

```mermaid
flowchart LR
    HOOK["esp_log_set_vprintf hook<br/>(format to stack buffer only)"] --> RING["2-4 KB spinlocked ring<br/>drop-oldest, dropped counter"]
    RING --> PUMP["log_pump task (low prio)"]
    PUMP --> UART0["UART0 TX"]
    UART0 --> S2["M4 Serial2"] --> ASM["line assembler<br/>(budget-cut → drop line)"] --> USB["USB CDC"]
    RING --> SINK["link sink"] --> L["LOG_GET → LOG_DATA"] --> ASM
```

The hook does no I/O (it is re-entrant across tasks; the IDF default
blocks the logging task itself). UART relay works before the link exists
and survives panic/WDT resets (backtraces bypass `esp_log`); the link sink
is structured and loss-accounting (`next_seq`/`dropped_total`; a gap means
records were lost, `next_seq` going backwards means the ESP rebooted).

## 8. Flashing — host-streamed through the running app

The ESP image (≈ 1.27 MB merged) does not fit in the M4's spare flash, so
it is never resident on the board; the M4 is the flasher and the image
arrives over USB.

```mermaid
sequenceDiagram
    participant T as esptool (host)
    participant M as M4 app (bridge)
    participant R as ESP ROM loader
    T->>M: ROM SYNC frame on USB CDC
    Note over M: detect SYNC → drop link,<br/>GPIO0 low + EN pulse (download mode),<br/>bridge USB↔Serial2
    loop stream
        T->>M: esptool block write
        M->>R: same bytes on Serial2
        R-->>M: ACK
        M-->>T: ACK
    end
    Note over M: bridge timeouts: 10 s idle (loader never answered),<br/>30 s after it did (silent full-chip erase)
    R-->>M: app reboots, HELLO banner on UART
    M-->>T: banner relayed → flashboth.py verifies
```

`merged.bin` is padded from offset 0 (bootloader @0x1000, partition table
@0x8000, app @0x10000) so `esptool --before no-reset --after no-reset
write-flash 0 merged.bin` works through the bridge. The desktop path is
`flashboth.py`; a WebSerial browser flasher can drive the same wire
behavior (README, "Easy mode"). The display watchdog is paused during a
bridge and keeps feeding the hardware watchdog.

## 9. Versioning and build

- `VERSION` → `common/version.h` (`TL_PROTO_MAJOR`, `TL_PROTO_MIN_ESP_MINOR`,
  `TL_ESP_VERSION`, `TL_ESP_BUILD_ID_EXPECTED`) regenerated pre-build by
  `scripts/gen_version.py` (wired via both envs' `extra_scripts`);
  `esp32/src` reads identity from `esp_app_get_description()`, never from
  hand-maintained constants.
- `HELLO` is issued on boot, on every link re-establishment, and whenever
  `STATUS.uptime_s` goes backwards — so "the ESP rebooted into a different
  image" is caught on the next poll by comparing `STATUS.proto_major`/
  `build_id` against the cached HELLO values.
- `./build.sh`: host `tb_link` tests → `samd51` main → `samd51`
  passthrough (recovery bridge env) → `esp32` → `merged.bin`.

## 10. Testing strategy

| Layer | What | Where |
|---|---|---|
| Host C tests | framing/CRC (`common/tb_link/test/`) | `./build.sh` |
| M4 native suites | master, gate, ladder, cfg_map, track_state, settings — compiled with the real `core/*.cpp` against the shared link | `g++ -std=c++17 -Wall -Wextra -Werror -Icommon -Icommon/tb_link -Isamd51/src/main -Isamd51/src/main/core -o /tmp/<t> samd51/test/<t>.cpp samd51/src/main/core/*.cpp samd51/src/main/generated/tables.cpp common/tb_link/link.c common/tb_link/crc32.c` |
| ESP native suites | cfg blob, compose, quota, roster/pick | `esp32/test/run_tests.sh` |
| On-device | 5 s heartbeat, burn-in log, quota-header adoption probes | hardware |

Native tests verify algorithm correctness (state machines, quota math,
compose layout); the on-device burn-in is where integration issues
(relay truncation, header adoption, widening behavior) surface — each one
found there is recorded as a D-entry in `SPEC.md` so the spec stays ahead
of the bugs.

## 11. Design decision log (summary)

The authoritative log with exact wording lives in `SPEC.md`; the load-bearing
decisions:

| D | Decision |
|---|---|
| D4 | Settings live on the M4 (flash-backed); the ESP receives a versioned blob and acks. |
| D5 | Radius widening up to `MAX_RADIUS_NM` on empty sky, hysteresis-gated (each cycle bills quota). |
| D6 | Host writes to `settings.json` clear the SdFat cache → live apply, no reflash. |
| D7 | Buttons: UP = view cycle (tracker ⇄ status), DOWN = `TRACK_REFRESH`. |
| D9/D10 | Fixed brightness, single-screen layout, sentinel rendering — no page rotation, animation or QR in this pass. |
| D11 | Quota: keep the honest local default (BUDGET) when the API exposes no headers (keyed tier); adopt headers when exposed. |
| D13 | Adopted reset epoch is UTC midnight; pacing divides by time-to-UTC-midnight. |
| D15 | No type in the feed → display the tail number; identity carry-forward is per-field. |
| D16b | `usable()` rejects records with no numeric `dst` (deviates from matrix2's Python, which scored them prox 1.0). |
