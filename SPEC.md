# MatrixPortal M4 Dual-Chip Link — Interface Specification

**Status:** Locked implementation spec for `matrix3/`. This is the complete surface each side
implements so the two firmwares build independently and interoperate. Revisions bump §0.

**Amendments vs the working-agreement draft are marked [amended].** Nothing has shipped;
v1 fields may be added freely. Once either image is flashed to hardware, version discipline
(§10) applies.

## 0. Decision log (v1.2)

| # | Decision |
|---|---|
| D1 | Full working tracker: link + ESP API logic + M4 display, one pass. |
| D2 | Bare Arduino/PlatformIO on both chips. CircuitPython abandoned on the M4. |
| D3 | Settings live on the 2 MB QSPI flash exposed as a USB MSC drive (matrix2 pattern), **not** internal flash. M4 reads `settings.json` at boot and re-reads it every 15 s; changed values push `CFG_SET`. |
| D4 | `BUDGET` in the settings file is an **override**. Unset (or 0) ⇒ `daily_budget=0` = **AUTO**: the pacer adopts the server's `x-ratelimit-limit` as the budget and paces on the header's `x-ratelimit-remaining` ÷ time-to-UTC-midnight (the header semantics verified live: `limit` arrives as `"500, 500;w=86400"`, leading int = the window budget). Until the first headers land, AUTO runs on the 500/day default. Note: the seeded settings.json carries `BUDGET: 500` explicitly — delete the key to enable AUTO. |
| D5 | API key optional. Present → `x-api-key` header; absent → anonymous. Key never echoed back. |
| D6 | Flashing: the **running M4 app** bridges USB↔Serial2 when it sees the ESP ROM loader SYNC frame — no separate firmware, no reflash dance. `flashboth.py` = one command. Standalone passthrough build is a board-recovery fallback only. |
| D7 | Buttons: DOWN = `TRACK_REFRESH` (force re-fetch), UP = cycle track view → status page. |
| D8 | New top-level `adsb/matrix3/`; `matrix/` and `matrix2/` frozen read-only reference. |
| D9 | Display: single track screen + status page; layout ported from matrix2 (compose/layout/renderer). |
| D10 | Target selection: port matrix2's branch-and-bound picker (rarity scoring) to the ESP, plus the spec's hysteresis. |
| D11 | Empty-sky radius widening kept (×4 steps, ceiling `MAX_RADIUS_NM`, max 2 widening rounds). |
| D12 | Carrier: `carrier_icao` populated day one; `HAS_CARRIER` = non-empty name **or** ICAO. Airline icons render day one (3-tier resolution, drive-first). |
| D13 | Type enrichment owned by the **M4** (user steering 2026-12-20): the ESP does not call hexdb for types; it fills `type` from roster `t` (else normalized `desc`), and the M4 resolves display labels from its own drive/tables — lookup and replace. |
| D14 | Hardware on the bench; first flash happens only when asked. |
| D15 | **Bench lessons, 2026-12-21** (all paid on hardware, all in code): the ROM SYNC trigger is the byte-exact `C0 00 08 24 00 00 00 00 00 07 07 12 20` — the draft's `55 57` shape never occurs on the wire; the ESP slave bus MUST set `spi_bus_config_t.max_transfer_sz = 4128`; the bridge exits **cleanly** (re-arm + re-HELLO) — the upstream both-chips-reset exit wedged the pair after every flash; the master's pending ring must **evict-oldest** when full (an unanswered-jam otherwise leaves the gate DOWN forever — and the evict must use an index: a C++ reference "rebind" silently copies the struct); cfg v2 widened `key` to 64 (v1 truncated a real 50-char feeder key → "invalid api key"); identity fields (`flight`/`t`/`desc`) are carried forward for the tracked hex because adsb.lol drops them between updates. |
| D16b | `usable()` rejects records with **no numeric `dst`** (deviating from matrix/pick.py, which mapped a missing distance to 0 nm): a dst-less record can't be placed on the range screen and scored prox 1.0, displacing real traffic — an airport tug's "FETCHER." registration won tracking (paid on hardware 2026-12-21). |
| D16 | Console readability is a requirement: compact relay lines, a human heartbeat, known-noise filters (the arduino core's per-close EBADF), and per-publish `[pub]` summary lines. The 1200-baud-touch upload and the bridge both count as deliberate reboots for soak accounting; a soak window resets on any error-caused reboot. |

## 1. Purpose and scope

This document defines the interface between the **SAMD51 ("M4")** and the **ESP32** firmware on
an Adafruit MatrixPortal M4 running an ADS-B aircraft tracker. It is the complete surface each
side must implement so the two firmwares can be built independently and still interoperate.

In scope: physical link, framing, message types, payload layouts, capability negotiation,
version compatibility, reset/recovery, logging, and the flashing procedure.

Out of scope: internal module structure of each firmware beyond what §12 and §19 fix.

## 2. Hardware baseline

| | SAMD51J19 (M4) | ESP32-WROOM-32E |
|---|---|---|
| Flash | 512 KB (app starts at 0x4000) | 4 MB (in-module) |
| RAM | 192 KB | ~300 KB usable, **no PSRAM** |
| USB | native — HID, CDC, MSC, UF2 bootloader | none |
| Extra storage | 2 MB QSPI → FAT volume, **USB MSC drive** | NVS only |

Link wiring (fixed; no mux, no rework):

| Signal | SAMD51 | ESP32 |
|---|---|---|
| SCK | 34 (SERCOM3) | GPIO18 |
| MOSI | 36 | GPIO14 |
| MISO | 35 | GPIO23 |
| CS (active low) | 33 | GPIO5 |
| READY | 31 (input, pulldown) | GPIO33 (out) |
| ESP EN (reset) | 30 | — |
| ESP GPIO0 strap | 29 | GPIO0 |
| UART0 | Serial2 (27/28) | UART0 |

**READY is inverted relative to NINA firmware:** high = "my response is loaded, clock it".
With a pulldown on the M4, a dead or booting ESP reads as *not ready* — the safe state.

**USB MSC drive [amended]:** the QSPI flash mounts as a TinyUSB MSC device (proven Adafruit
pattern, `msc_external_flash` + SdFat_Adafruit_Fork — see matrix2 `src/device/qspi_settings.*`).
Drive contents:

```
settings.json    provisioned keys (§3.1)
README.txt       key/format documentation (written at seed time)
types/<CODE>     raw file = display-label override (395 shipped)
icons/<CODE>     8-bit indexed BMP per airline/operator code (234 shipped)
nicknames.txt    "CODE: Name" lines, '#' comments (display only)
.populated       marker, written LAST at first-boot seed
```

First boot formats the volume FRESH (destroys old CIRCUITPY data — accepted), then writes the
whole shipped set + marker. Marker absent ⇒ next boot re-seeds idempotently. Concurrency rule
carried verbatim from matrix2: TinyUSB device task + all FS access share the one `loop()`
thread; per-lookup curation reads return false on any failure so a deleted file can never
wedge the app.

### 3.1 Settings file (the M4 owns it)

Flat JSON, whitelisted keys, unknown keys ignored, malformed JSON keeps previous settings.
Bad/out-of-range values ignore that key and keep the default. Keys:

| Key | Meaning | Goes to |
|---|---|---|
| `WIFI_SSID` / `WIFI_PASSWORD` | join credentials | ESP via `CFG_SET` |
| `API_KEY` | adsb.lol key, optional | ESP via `CFG_SET` |
| `LAT` / `LON` | observer position, decimal degrees | ESP via `CFG_SET` (×1e5) |
| `RADIUS_NM` / `MAX_RADIUS_NM` | base search radius / widening ceiling | ESP via `CFG_SET` |
| `BUDGET` | daily request budget; **unset/0 = AUTO** (adopt the server's `x-ratelimit-limit`) | ESP via `CFG_SET` |
| `MIN_INTERVAL` | pacing floor (s), default 30 | ESP via `CFG_SET` |
| `COUNTRY` | observer ISO country (intl bonus) | ESP via `CFG_SET` |
| `DEBUG_BAR` | "1"/"true"/"yes" = 20 px countdown bar | M4 only, live |

Because everything user-visible reaches the ESP through `CFG_SET`, **every key applies live**
[amended vs matrix2's reboot rule]: a settings poll that detects change sends `CFG_SET`; the
ESP acks and applies. A change classified "any other key changed" no longer reboots — it
re-sends cfg. M4-local keys (`DEBUG_BAR`) apply immediately. Altitude floors/ceilings are not
settings-file keys (none existed in matrix2); they ride cfg defaults (0/0) unless later added.

## 3. Ownership

| Concern | ESP32 | SAMD51 |
|---|---|---|
| WiFi, DHCP, DNS, SNTP, TLS, HTTP | **owns** | — |
| adsb.lol fetch, parse, target selection | **owns** | — |
| Route lookup, caching, plausibility gate | **owns** | — |
| Progress / remaining / ETA computation | **owns** | — |
| Quota accounting, backoff, `poll_s` clamping | **owns** | — |
| hexdb aircraft-type enrichment | — | **owns** (drive/table lookup and replace) |
| The snapshot record | **owns** (produces) | reads |
| Settings file on the USB drive | receives values via `CFG_SET` | **owns — reads, monitors, pushes** |
| Icon/type/nickname curation files | — | **owns** (drive reads) |
| Display rendering, layout, animation, dwell | — | **owns** |
| USB (CDC + MSC), filesystem, panel refresh | — | **owns** |
| Reset authority over the other chip | own watchdog | **owns** (pulses ESP EN) |
| Link CRC / retry | owns | owns |
| Watchdogs | own tasks + chip | own loop |

### Hard invariants

1. The M4 never forms a network request, never parses JSON, and never interprets an HTTP
   status as anything but an opaque number in a telemetry field.
2. `TRACK_GET` never blocks and never triggers network activity.
3. No wait on the M4 is unbounded.
4. The ESP never blanks the display; it only reports state. The M4 decides what is shown.
5. While the USB drive is mounted MSC-active, the M4 never writes to it (read-only at
   runtime; writes happen only during first-boot seeding with MSC quiesced).

## 4. Physical layer

- SPI mode 0, MSB first, 8 MHz.
- **Every transaction is exactly 4128 bytes in both directions** (4 KB payload plus framing;
  a multiple of 4 because the ESP32 SPI-slave DMA requires it).
- The ESP32 SPI slave requires its TX buffer preloaded before CS falls, so responses trail
  requests by one transaction:

```
txn N:    M4  -> REQ(seq=s)        ESP -> response to N-1 (discarded)
txn N+1:  M4  -> NOP(seq=s+1)      ESP -> RESP(seq=s)
```

One transaction ≈ 4.1 ms of wire time. Budget: `STATUS` every 250 ms (≈ 8 ms per poll),
`TRACK_GET` ≈ 1 Hz, `LOG_GET` only when the ESP reports pending records.

## 5. Framing

```
off    size  field
0      1     'T'
1      1     'L'
2      1     type       request type; a response is type | 0x80
3      1     status     0 = OK in requests; see §6
4      2     seq        u16 LE, master's sequence, echoed in the response
6      2     len        u16 LE, payload length, 0..4116
8      len   payload
8+len  4     crc32      u32 LE over bytes [0, 8+len)
...          pad to 4128 with zeroes (ignored on read)
```

Rules:

- Bad magic or out-of-range `len` → `ERR_FRAMING`. CRC mismatch → `ERR_CRC`.
- All-zero and all-0xFF transfers fail the magic check, so a dead slave is detectable without
  a timeout.
- A slave that could not read the header at all answers `type=0xFF, status=ERR_FRAMING,
  seq=0xFFFF`. Consequently no request type may be 0x7F's response slot confused with it:
  **the M4 accepts a type-0xFF frame as `HELLO_RESP` only when `status==OK` and `seq` equals
  the sequence it sent; a type-0xFF frame with `seq==0xFFFF` or non-OK status is a
  framing-garbage answer** [amended — codifies the collision rule].
- All-zero / all-0xFF transfers fail the magic check, so a dead slave is detectable without a
  timeout.

## 6. Status codes

| Code | Name | Meaning |
|---|---|---|
| 0x00 | OK | |
| 0x01 | ERR_CRC | CRC mismatch |
| 0x02 | ERR_FRAMING | bad magic, bad length |
| 0x03 | ERR_TYPE | unknown request type |
| 0x04 | ERR_NOT_READY | valid request, nothing to return yet |
| 0x05 | ERR_STALE | id in request does not match the held item |
| 0x06 | ERR_INDEX | index out of range |
| 0x07 | ERR_LEN | payload length invalid for this type |
| 0x08 | ERR_DECODE | ESP could not produce valid data |
| 0x09 | ERR_NO_MEMORY | |
| 0x0A | ERR_OFFSET | resume point mismatch (flashing) |
| 0x0B | ERR_CFG_VER | unknown `tl_cfg.version` |
| 0x0C | ERR_UNSUPPORTED | peer lacks the capability or version for this op |

A data-producing failure is **a status code, never payload bytes**.

## 7. Type registry

| Type | Name | Direction | Notes |
|---|---|---|---|
| 0x00 | `NOP` | M4 → ESP | pipeline filler; always valid |
| 0x01 | `STATUS` | M4 → ESP | polled every 250 ms |
| 0x06 | `SETUP` | M4 → ESP | reserved; AP provisioning (not built this pass) |
| 0x10 | `CFG_SET` | M4 → ESP | response 0x90 `CFG_ACK` |
| 0x20 | `TRACK_GET` | M4 → ESP | response 0xA0 `TRACK_DATA` |
| 0x22 | `TRACK_REFRESH` | M4 → ESP | response 0xA2, empty; ESP may decline per quota policy |
| 0x30 | `LOG_GET` | M4 → ESP | response 0xB0 `LOG_DATA` |
| 0x7F | `HELLO` | M4 → ESP | response 0xFF `HELLO_RESP`; **layout frozen forever** |

Types 0x02–0x05 (`ANIM_INFO`, `GET_FRAME`, `RELEASE`, `SKIP`) belong to a superseded generic
image-slot design. The M4 renders locally; omit them.

`OTA_*` over the link is tabled. Flashing is host-streamed through the M4 (§14).

## 8. Payload layouts

All multi-byte fields little-endian. All structs packed. Unknown trailing bytes are ignored;
reserved bytes must be written as zero and ignored on read. Fixed-width character fields are
ASCII, NUL-padded, and never NUL-guaranteed beyond their width.

### 8.1 `HELLO` (0x7F) → `HELLO_RESP` (0xFF) — 64 bytes, layout frozen forever

| Off | Type | Field |
|---|---|---|
| 0 | u16 | `proto_major` |
| 2 | u16 | `proto_minor` |
| 4 | u32 | `caps` |
| 8 | char[24] | `fw_semver`, NUL-padded |
| 32 | u32 | `build_id` (YYYYMMDD × 100 + seq) |
| 36 | u32 | `image_sha_prefix` — first 4 bytes of the app ELF SHA |
| 40 | u32 | `compile_epoch` |
| 44 | u32 | `image_size` |
| 48 | u8 | `hw_rev` |
| 49 | u8[15] | reserved, zero |

`HELLO` carries no payload and triggers no work. The ESP fills the version fields from
`esp_app_get_description()`, not from hand-maintained constants. This is the only message
whose layout may never change.

### 8.2 `STATUS` (0x01) — request 24 B, response 60 B

Request payload — M4 telemetry, **informational; the ESP must not act on it** [amended —
exact layout fixed]:

| Off | Type | Field |
|---|---|---|
| 0 | u32 | `uptime_s` |
| 4 | u8 | `display_state` (M4-internal top-level state) |
| 5 | u8 | `brightness` 0..255 |
| 6 | u8[2] | reserved |
| 8 | u32 | `free_ram` |
| 12 | u16 | `last_track_seq` (last rendered TRACK_DATA.seq) |
| 14 | u8[10] | reserved |

Response:

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `wifi_state` (0 none, 1 associating, 2 has IP) |
| 1 | i8 | `rssi` |
| 2 | u8 | `track_state` (§8.4) |
| 3 | u8 | `last_http_code` (0 if the last fetch succeeded) |
| 4 | u32 | `cfg_crc` |
| 8 | u32 | `uptime_s` |
| 12 | u32 | `heap_free` |
| 16 | u16 | `fetch_ok` |
| 18 | u16 | `fetch_fail` |
| 20 | u16 | `quota_rem` (0xFFFF = unknown) |
| 22 | u16 | `poll_next_s` |
| 24 | u16 | `log_pending` |
| 26 | u16 | `log_dropped` |
| 28 | u32 | `log_next_seq` |
| 32 | u16 | `proto_major` |
| 34 | u16 | `proto_minor` |
| 36 | u32 | `build_id` |
| 40 | u32 | `ip` (0 = none) |
| 44 | char[16] | `fw_semver` |

### 8.3 `CFG_SET` (0x10) → `CFG_ACK` (0x90) — 204 B [amended, v2]

```c
#define TL_CFG_VER 2u
struct tl_cfg {            /* 204 bytes, packed */
  u8   version;            /* TL_CFG_VER */
  u8   flags;              /* bit0 routes enabled, bit1 include on-ground, bit2 LOG_LINK */
  u8   country[8];         /* observer ISO country, "" = none (intl bonus) */
  i32  lat_e5;             /* latitude  × 1e5 */
  i32  lon_e5;             /* longitude × 1e5 */
  u16  range_nm;           /* 1..250, base search radius */
  u16  max_range_nm;       /* widening ceiling; 0 = 250 */
  u16  poll_s;             /* requested interval; the ESP may only lengthen it */
  u16  min_interval_s;     /* pacing floor; 0 = 30 */
  u16  daily_budget;       /* 0 = 500 */
  i16  alt_min_ft;         /* 0 = no floor */
  i16  alt_max_ft;         /* 0 = no ceiling */
  u8   key_len;            /* 0..64 */
  u8   key[64];            /* x-api-key value, NOT NUL-terminated */
  u8   watch_cs[9];        /* optional preferred callsign, NUL-padded */
  u8   wifi_ssid_len;      /* 0..32 */
  u8   wifi_ssid[32];
  u8   wifi_pass_len;      /* 0..64 */
  u8   wifi_pass[64];
};
```

v1 capped the key at 40 bytes and silently truncated a real 50-char
adsb.lol feeder key ("invalid api key" on every poll — paid on hardware
2026-12-21); v2 widens `key` to 64 and bumps `TL_CFG_VER`, so an old ESP
rejects v2 blobs cleanly with `ERR_CFG_VER`.

`CFG_ACK` payload: `{ u32 applied_crc; u8 flags; u8 reserved[3]; }`, where `flags` bit0 =
`adjusted` (the ESP clamped/normalized something).

Rules:

- **The API key and the WiFi password are never echoed.**
- The ESP persists the blob **with its version** in NVS and rejects unknown versions with
  `ERR_CFG_VER`.
- The M4 sends `CFG_SET` when `crc32(cfg)` differs from `STATUS.cfg_crc` (always after a
  successful `HELLO`), and again whenever a settings poll re-classifies the file as changed.
- `poll_s` is a request. The ESP clamps it to `max(poll_s, min_interval_s)` and sets
  `adjusted` if it changed anything. Quota pacing may lengthen it further (§12).

### 8.4 `TRACK_GET` (0x20) → `TRACK_DATA` (0xA0) — 164 bytes [amended]

| Off | Type | Field |
|---|---|---|
| 0 | u8 | `state` |
| 1 | u8 | `flags` |
| 2 | u16 | `seq` — increments **only when the tracked target changes** |
| 4 | u32 | `hex` |
| 8 | char[9] | `callsign` |
| 17 | char[9] | `reg` |
| 26 | char[5] | `type` (ICAO type designator) |
| 31 | char[5] | `orig_icao` |
| 36 | char[4] | `orig_iata` |
| 40 | char[5] | `dest_icao` |
| 45 | char[4] | `dest_iata` |
| 49 | char[20] | `orig_name` |
| 69 | char[20] | `dest_name` |
| 89 | i32 | `alt_ft` — `0x7FFFFFFF` = unknown |
| 93 | u16 | `gs_kt` — `0xFFFF` = unknown |
| 95 | u16 | `track_deg10` |
| 97 | u16 | `dist_nm10` |
| 99 | u16 | `brg_deg` |
| 101 | u8 | `progress_pct` — `0xFF` = unknown |
| 102 | u16 | `remain_nm10` |
| 104 | u16 | `eta_min` — `0xFFFF` = unknown |
| 106 | i32 | `lat_e5` |
| 110 | i32 | `lon_e5` |
| 114 | u16 | `age_s` — since the position report |
| 116 | u16 | `fetch_age_s` — since the last successful fetch |
| 118 | u16 | `poll_next_s` |
| 120 | u16 | `quota_rem` |
| 122 | u8 | `http_code` |
| 123 | i8 | `rssi` |
| 124 | char[4] | `carrier_icao` |
| 128 | char[3] | `carrier_iata` |
| 131 | char[24] | `carrier_name` |
| 155 | u8 | `carrier_src` |
| 156 | u8[4] | reserved, zero |
| 160 | u16 | `query_range_nm10` — the radius the ESP actually queried (post-widening), ×10; **0 = unknown** [added] |
| 162 | u8[2] | reserved, zero |

**`flags` bits:** `ON_GROUND`, `EMERGENCY`, `ROUTE_KNOWN`, `ROUTE_PLAUSIBLE`, `HAS_TYPE`,
`HAS_REG`, `FROM_CACHE`, `HAS_CARRIER`.

**`state` values:**

| Value | Name | Meaning |
|---|---|---|
| 0 | `NONE` | configured and polling, nothing in range |
| 1 | `SEARCHING` | no successful fetch since configuration |
| 2 | `TRACKING` | fresh data for the current target |
| 3 | `STALE` | had a target; last fetch failed or is old |
| 4 | `NO_ROUTE` | tracking; route unknown (normal for GA/private; not an error) |
| 5 | `NO_WIFI` | association failed or no IP |
| 6 | `QUOTA` | 429 or budget exhausted; see `poll_next_s` |
| 7 | `AUTH` | 401/403 — bad or revoked key |
| 8 | `HTTP` | other upstream failure |

**Semantics:**

- **Absence is a sentinel, never zero.** Altitude 0 is a real reading (on the ground);
  unknown is `0x7FFFFFFF`. Empty string means unknown. The display shows a placeholder for
  sentinels rather than deciding whether the ESP succeeded.
- `TRACK_GET` copies the current snapshot out of a double buffer. Fetching happens on the
  ESP's own clock and swaps the buffer atomically. No fetch, TLS or parse ever occurs inside
  a transaction.
- `seq` is the display's animation key: when it changes, the target changed.
- **`HAS_CARRIER` is set when `carrier_name` or `carrier_icao` is non-empty** [amended].
  `carrier_src` enum: 0 = none, 1 = adsbdb `flightroute.airline.icao`, 2 = standing-data
  `airline_code`. `carrier_iata`/`carrier_name` stay empty until a name source exists.
- `type` [amended]: filled by the ESP from roster `t`, else the normalized 2–4 char
  alphanumeric `desc`, else empty (`HAS_TYPE` iff non-empty). The M4 resolves the display
  label (§18); the ESP never calls hexdb for types.
- `query_range_nm10` [added]: makes the widening visible to the M4 — the range
  screen labels the radius the ESP actually queried, and the plane's progress
  fraction uses it, so the plane can no longer park on the label for any
  target inside the widened radius. `0` (or a shorter record) ⇒ the M4 falls
  back to its settings `RADIUS_NM` (which under-labels widened queries).

**Compatibility note.** Offsets 0–123 are identical to the 128-byte revision; 0–159 to the
160-byte revision. A shorter reader stops at its own end and treats the later fields as
absent (a 128-byte reader clears `HAS_CARRIER`); readers of the 160-byte revision get
`query_range_nm10 = 0` and fall back to their own settings. `CAP_CARRIER` (§9) advertises
the extended record.

### 8.5 `LOG_GET` (0x30) → `LOG_DATA` (0xB0)

Request: `{ u16 since_seq; u8 level_min; u8 max_records; }`

Response:

```
u16 next_seq          next sequence the ESP will use
u16 dropped_total     records lost since ESP boot
u8  count             records in this frame
u8  flags             bit0: more pending
u16 reserved
count x {
  u16 seq             monotonic, wraps
  u32 ts_ms           esp_log_timestamp(): ms since ESP boot
  u8  level           0 E, 1 W, 2 I, 3 D, 4 V
  u8  tag_len         <= 24   [amended — cap]
  u8  msg_len         <= 160  [amended — cap]
  char tag[tag_len]   not NUL-terminated
  char msg[msg_len]   no trailing newline
}
```

The ESP truncates at the caps when enqueuing (never drops a record for being long). A
sequence gap means records were lost. `next_seq` going backwards means the ESP rebooted. The
M4 issues `LOG_GET` only when `STATUS.log_pending > 0`.

## 9. Capability bits

`CAP_QUOTA`, `CAP_ROUTES`, `CAP_TRACK_REFRESH`, `CAP_LOG`, `CAP_CARRIER`.

Each request type carries `min_proto_minor` and `requires_caps` in a **dispatcher table**, so
"don't send what the peer cannot parse" is one table rather than checks scattered through
call sites. Adding a feature means adding a row.

## 10. Compatibility gate

Three separate questions, three separate fields. Never collapse them.

| Question | Fields | Failure action |
|---|---|---|
| Can we talk? | `proto_major`, `proto_minor` | hard stop |
| What can it do? | `caps` | degrade |
| Is this the build I shipped? | `build_id`, `fw_semver` | offer an update (cosmetic) |

```c
LINK_DOWN     // no reply or garbage           -> "NO ESP32", run the reset ladder
NOT_TL        // framed but ERR_TYPE           -> "ESP: WRONG FIRMWARE", refuse CFG/TRACK
INCOMPATIBLE  // proto_major mismatch          -> refuse CFG/TRACK at the link layer
TOO_OLD       // minor or caps short           -> allow what caps permit, show a nag
OK
```

Rules:

- `HELLO` is issued on boot, on every link re-establishment, and whenever
  `STATUS.uptime_s` goes backwards.
- `STATUS.proto_major` and `STATUS.build_id` are compared against the cached `HELLO` values
  on every poll — two integers that catch "the ESP rebooted into a different image".
- **Never gate on `fw_semver` equality.** That would force a two-chip reflash for every ESP
  tweak.
- If `proto_major` mismatches, the **link layer** refuses `CFG_SET` and `TRACK_GET`. A
  struct shifted by two bytes renders confident nonsense.
- **The refusal must never gate the flash trigger.** Flashing travels over USB and requires
  nothing from the ESP (§14).
- Version constants come from one generated header, `common/version.h`
  (`TL_PROTO_MAJOR`, `TL_PROTO_MIN_ESP_MINOR`, `TL_ESP_VERSION`, `TL_ESP_BUILD_ID_EXPECTED`),
  regenerated pre-build from a single `VERSION` file, plus a build-script assertion that both
  environments see the same major.

## 11. M4 link rules

- `link_xfer()` is the only function that touches SPI. It contains the only waits in the
  firmware, and all three are bounded:
  - READY high: **50 ms** (1000 ms when the ESP is decoding on demand)
  - transfer
  - READY low: **2 ms**

  On timeout: fail, increment the counter, return. Never loop.
- One transaction per `loop()` pass. Never two in flight. Nothing blocks.
- **Failure ladder:**

| Condition | Action |
|---|---|
| 12 failed polls (≈ 5–7 s) | pulse ESP EN; at most once per 30 s |
| 5 ESP resets with no success between | `NVIC_SystemReset()` |
| ESP never answered since boot | reset at most every 120 s |
| hardware watchdog (~16 s) | chip reset |

- Hardware watchdogs on both chips.

## 12. ESP32 task layout

- **Core 1, high priority, one task owns the SPI peripheral.** No network I/O, no flash
  writes. The `post_setup_cb` ISR raises READY. Build with the SPI-slave ISR in IRAM
  (`CONFIG_SPI_SLAVE_ISR_IN_IRAM`), otherwise a flash write can delay it and the M4's
  timeout is the only backstop.
- **Core 0:** WiFi/TLS/HTTP, JSON parse, route lookup, cache, decode.
- **SPI slave config gotchas (paid on hardware):** the slave bus MUST set
  `spi_bus_config_t.max_transfer_sz = 4128` — IDF otherwise caps the DMA
  transfer at 4094 B and every transaction dies with
  "txdata transfer > host maximum"; and keep `intr_flags = 0` — the
  prebuilt Arduino-ESP32 SDK does not ship
  `CONFIG_SPI_SLAVE_ISR_IN_IRAM`, so `ESP_INTR_FLAG_IRAM` is rejected at
  `spi_slave_initialize` (the M4's 50 ms READY timeout is the backstop).
- Snapshot double buffer; the link task copies whichever is current.
- Quota policy: pacer `max(min_interval_s, 86400 / daily_budget, seconds_to_reset /
  remaining)`; epoch-aligned day; at ≤2 remaining park until reset+5 s; honour `Retry-After`
  verbatim on a 429 (cap 6 h); one immediate out-of-band fetch permitted after a config
  change. Quota day+used counters persist in NVS.
- Target selection is the ported branch-and-bound picker (§18.4) with **hysteresis** — never
  switch while the current target is visible; require a challenger to be roughly 20 % closer
  — so `TRACK_DATA.seq` does not churn.

## 13. Logging — two transports, both required

| | UART relay | Link messages |
|---|---|---|
| Path | ESP UART0 TX → M4 Serial2 → USB CDC | ESP ring → `LOG_DATA` → M4 → USB CDC |
| Works before the link exists | yes | no |
| Survives panic / WDT reset | yes (backtraces bypass `esp_log`) | no |
| Flow-controlled | no | yes (M4 pulls) |
| Structured, with loss accounting | no | yes |

**ESP side.** Install `esp_log_set_vprintf()` as a hook that only formats into a stack buffer
and copies into a 2–4 KB spinlocked ring (drop-oldest, increment `dropped`). No I/O in the
hook — it is re-entrant across tasks. A separate low-priority `log_pump` task drains the ring
to UART0 and to the link sink. This removes the ESP-IDF default behaviour where a blocked
console write stalls the logging task itself.

**M4 side.**

- UART relay: line-assemble `Serial2` bytes and print with an `[esp:uart]` prefix.
- Link sink: print with `[esp:link +<ts_ms> <level>]` and a
  `[esp:link <a>-><b>: N lines lost]` marker on a sequence gap.
- Output gate: check `Serial.dtr()` before writing; treat a zero-length write as a drop and
  **never retry it**; cap ~256 bytes per pass. (`SerialUSB.availableForWrite()` is a constant
  on this core — do not trust it.)
- Do not drain the UART behind a long operation; one small chunk per loop pass.

**M4-side contract (paid on hardware):** the per-pass CDC budget must be reset every
`loop()` pass (`log_out_pass_begin()`); it is a one-shot counter otherwise — the first 256
bytes ever written consume it and the console goes permanently silent.

**First link-sink line on connect:**

```
adsb-tracker <semver> (<build_id>) proto <major>.<minor>
```

## 14. Flashing — in-app bridge, host-streamed [amended]

The ESP image (≈ 1.26 MB) does not fit in the SAMD51's ≈ 420 KB of spare flash, so it is
never resident on the board. **The running M4 app is the flasher's bridge** — no separate
firmware upload is needed:

1. PlatformIO uploads the M4 (1200-baud touch, no buttons).
2. The M4's app watches USB CDC for the ESP ROM loader's SYNC frame — the
   byte-exact sequential pattern `C0 00 08 24 00 00 00 00 00 07 07 12 20`
   (the real esptool/WebSerial sync; the draft's `55 57` shape never occurs
   on the wire). On seeing it: drop the SPI link (deassert CS), pause link
   polling, the reset ladder and the display watchdog; strap the ESP into
   download mode (GPIO0 low → EN pulse 100 ms → GPIO0 back to INPUT — the
   strap is only sampled at reset); then bridge USB ↔ Serial2
   bidirectionally. Keep feeding the hardware watchdog; keep servicing
   TinyUSB/drive_task.
3. The host writes the merged image — `esptool --before no-reset --after
   no-reset --baud 115200 write-flash 0 <merged.bin>` (115200 = the ROM's
   boot baud; proven through this bridge) — through the running app. The
   bridge times out to normal operation after 10 s of no loader traffic
   before the loader first answers, and 30 s of silence after it did (a
   full-chip erase is silent for seconds).
4. The bridge exits **cleanly** (the upstream both-chips-reset exit wedged
   the pair after every flash — paid 3× on hardware): boot the ESP's app
   (GPIO0 high + EN pulse, then the strap pin back to INPUT), re-arm
   Serial2 and the SPI link, and hand control back to the app, which
   re-runs `HELLO` on the next pass. Closing the port falls out of the
   idle rules (30 s) — nothing depends on a port-close event.

A standalone `-e passthrough` M4 build (~12 KB) is kept as the **board-recovery fallback**
(bridge without the app). After flashing, on `INCOMPATIBLE`, allow **one** forced flash per
boot (each bridge exit resets the board, so the guard is naturally per-boot) rather than
looping.

**Build target `flashboth`:** M4 upload, wait for CDC re-enumeration, push the ESP image
through the running app's bridge, verify the build id. M4 first, so a failed ESP write leaves
a working bridge. `esp32/scripts/merge_bin.py` produces `merged.bin` (bootloader + partition
table + app at their flash offsets).

## 15. Project layout

PlatformIO, two environments sharing `common/tb_link/` (framing, CRC32, packed structs,
`version.h`):

```
Flyover3/
  VERSION
  SPEC.md                    this document
  common/version.h           generated pre-build from VERSION
  common/tb_link/{link.h, crc32.c, crc32.h}
  common/tb_link/test/       host-native framing/CRC tests
  samd51/
    platformio.ini           board = adafruit_matrix_portal_m4, TinyUSB MSC
    src/main/                display + settings + link + bridge + usb-drive
    src/passthrough/         standalone bridge, emergency fallback
    scripts/flashboth.py
  esp32/
    platformio.ini           framework = arduino, 4 MB, BT off, -Os
    src/
    scripts/merge_bin.py
```

M4 library deps carried from matrix2's proven set: Adafruit TinyUSB, SdFat_Adafruit_Fork,
QSPI flash driver. Generated curation assets (types table, icon table) are produced by
matrix2's `tools/gen_data.py` flow and embedded in the M4 image; drive files override them.

## 16. Explicitly not doing

- Embedding the ESP image in M4 flash (1.26 MB against ≈ 420 KB spare).
- Modifying the UF2 bootloader. UF2 `familyID` filtering means a combined file would
  silently skip the ESP blocks.
- OTA over the link (tabled). Host-streamed flashing through the in-app bridge does not
  depend on the ESP's own stack, so it still works when the ESP is dead or incompatible.
- Requiring a separate firmware upload to flash the ESP.
- Using internal flash for settings — the USB drive owns settings (D3).
- Streaming frames or animations from the ESP for this device.
- Carrying log records inside `TRACK_DATA`.

## 17. Supplied API-side design (ESP32) [added — this closes the draft's open items]

**Endpoints and shapes** (carried from matrix/, verified against code):

- Roster: `GET https://api.adsb.lol/v2/point/{lat:.5f}/{lon:.5f}/{radius:.0f}`. Field
  whitelist: `hex, r, t, desc, flight, lat, lon, alt_baro, gs, ias, tas, baro_rate,
  geom_rate, dst, seen_pos`. `alt_baro == "ground"` ⇒ on-ground. Response size scales with
  radius (~928 B at r=10 → ~374 KB at r=250; empty roster 40–600 B).
- Never send `Accept-Encoding`; always `Connection: close`; no redirect following (plain :80
  answers 301 — used only as a burn-in round-trip).
- Route chain by callsign shape: N-tail (`^N\d`) → adsbdb `/v0/callsign/{cs}` first, hexdb
  `/api/v2/routes/{cs}` fallback (guaranteed 404, harmless). Airline callsigns →
  `vrs-standing-data.adsb.lol/routes/{first2}/{cs}.json` first (the CURRENT leg), adsbdb
  fallback. adsbdb shape `response.flightroute.{origin,destination}.{icao_code,iata_code,
  latitude,longitude,country_iso_name}` + `airline.icao`; standing-data shape `_airports[]`
  `{icao,iata,lat,lon,countryiso2}` + `airline_code`. Non-200 completes at header-finish
  (body never decoded); negative results cached 6 h.
- Aircraft type: `GET https://hexdb.io/api/v2/aircraft/{hex}` → `manufacturer`, `type`,
  `icao_type_code`; run when the display type is unknown, cache-first (NVS cache on the ESP).

**Streaming parse** (no JSON trees, port of the proven scanners): single 4 KB window, hunt
for the literal `"ac"`, straddle-safe tail keep = pattern-len−1, in-place compaction,
complete-object framing, per-key whitelist. Oversize mid-stream objects dropped and counted.
Top-8 candidate buffer, usable filter applied BEFORE ranking.

**Transport discipline** (the lessons matrix2 paid for): one TLS connection at a time;
TLS by hostname (SNI); write-0 = whole open failed → stop, 1 s, fresh open; partial write =
fail outright; Content-Length completion with a `truncated` classification (rd < 0.9×CL or
framing garbage = poll failed, never "no traffic"); 20 s stall watchdog; whole-open retry on
any establishment trouble.

**Quota** (matrix2 math, now ESP-side): pacer `max(min_interval_s, 86400/daily_budget,
seconds_to_reset/remaining)`; epoch-aligned day; ≤2 remaining ⇒ park until reset+5 s;
`x-ratelimit-remaining/limit/reset` headers parsed for telemetry; 503s bill quota; 429 →
`Retry-After` (cap 6 h); 401 ⇒ key suspension → wait daily reset+5 s (never fast-retry —
hammering extends suspension); 200-with-zero-body ⇒ 120 s throttle backoff; 200 with ≥2 KB
body and zero aircraft ⇒ 120 s + keep a JUNK-HEAD diagnostic ring; 400 on a well-formed
request ⇒ 120 s. Day+used persist in NVS.

**Widening** (D11): base `range_nm`; empty sky widens ×4 toward `max_range_nm` (default
250), at most 2 widening rounds; each round bills quota.

**Picker** (D10): port matrix2 `pick.cpp` + `rarity.cpp` verbatim in behavior — weights
prox 2.0, alt 1.0, route 1.5, rarity 2.0/intl 1.0; alt ceiling 35 kft; staleness 300 s;
usable filter before ranking; then the spec's hysteresis (no switch while visible, challenger
must be ~20 % closer; `watch_cs` overrides).

**Carrier** (D12): `carrier_icao` from adsbdb `airline.icao` or standing-data
`airline_code`; `carrier_src` per §8.4; `carrier_name` empty for now.

**Type** (D13, user steering 2026-12-20): the ESP does **not** call hexdb for aircraft types.
It fills `type` from roster `t`, else the normalized 2–4 char alphanumeric `desc`, else
empty. The M4 resolves the display label from its own drive `types/<CODE>` and generated
tables (§18). Route-chain hexdb (`/api/v2/routes/{cs}`) is route data — unaffected.

**Clock:** SNTP on the ESP; HTTP `Date` header fallback (the lesson: an epoch-zero clock
paced the quota pacer into 15-minute parks).

## 18. Supplied display-side design (M4) [added]

- Port matrix2's compose/layout/renderer + font5x7. Single track screen: line 1 = callsign
  (+ airline icon slot, 16 px) and state ornament; line 2 = route (orig → dest with IATA/
  ICAO per matrix2's layout logic, `---` sentinels for unknown); line 3 = progress bar +
  remaining/ETA + distance/bearing. All nine `state` values render (QUOTA/AUTH/HTTP/NO_WIFI
  states show the reason + `poll_next_s` countdown when useful).
- Status page (UP button): M4 version, ESP `fw_semver` + build_id, `proto_major.minor`,
  WiFi state/RSSI/IP, quota remaining, last HTTP code, heap, link error counters. USB CDC
  logging is the primary debug surface; the page is the on-device surface.
- Sentinels: `---` for unknown altitude (unknown ≠ 0), `·` placeholders for unknown strings;
  progress bar hides when `ROUTE_PLAUSIBLE` is clear.
- Brightness from settings; `DEBUG_BAR` countdown bar per matrix2.
- Icons: 3-tier resolution keyed by operator code (route airline ICAO, else 3-letter
  alphabetic callsign head): drive `icons/<CODE>.bmp` → compiled-in generated table →
  builtin specs (plane/home). Type labels: drive `types/<CODE>` → compiled-in generated
  table → raw designator (the ESP sends the code; the M4 owns the lookup). `nicknames.txt`
  read per lookup with fail-safe fallback to the compiled-in tables.
- Dwell/animation: port matrix2's marquee timing; `seq` change resets the animation key.
