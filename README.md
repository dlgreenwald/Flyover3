# matrix3 — dual-chip MatrixPortal ADS-B tracker

Custom firmware pair for the Adafruit MatrixPortal M4. The **SAMD51 (M4)** owns the panel,
USB (CDC + the 2 MB QSPI flash as a USB drive), settings and the SPI link master. The
**ESP32-WROOM-32E** owns WiFi/TLS/HTTP and everything adsb.lol: fetch, streaming parse,
target selection (rarity picker), routes, quota. The wire contract is in
[SPEC.md](SPEC.md) — read it before touching either side.

```
common/tb_link/    shared framing/CRC (host-tested: gcc test_tb_link.c)
samd51/            M4 app + `passthrough` recovery env + scripts/flashboth.py
esp32/             ESP app + scripts/merge_bin.py
```

## Settings

Edit `settings.json` on the drive the board exposes over USB (same workflow as matrix2,
minus CircuitPython). Keys: `WIFI_SSID`, `WIFI_PASSWORD`, `API_KEY`, `LAT`, `LON`,
`RADIUS_NM`, `MAX_RADIUS_NM`, `BUDGET` (default 500), `MIN_INTERVAL` (default 30),
`COUNTRY`, `DEBUG_BAR`. The M4 re-reads the file every 15 s and pushes `CFG_SET` to the
ESP — no reboot needed. First boot formats the drive fresh and seeds `settings.json`,
`README.txt`, `types/<CODE>`, `icons/<CODE>`, `nicknames.txt`.

## Building

```sh
./build.sh                              # host link tests + all three firmware envs
pio run -d samd51 -e main             # M4 app only
pio run -d esp32                        # ESP app only
```

## Flashing

One command, no reflash dance (SPEC §14/D6): the running M4 app itself bridges USB ↔
Serial2 when it sees the ESP ROM loader sync.

```sh
python3 samd51/scripts/flashboth.py            # upload M4, then ESP via bridge
python3 samd51/scripts/flashboth.py --skip-m4  # ESP image only
```

The M4 `passthrough` env (~12 KB standalone bridge) exists only as board-recovery
fallback. First flash happens only on user go-ahead (bench device).

## Buttons

DOWN = force `TRACK_REFRESH` (quota-aware). UP = cycle track view / status page
(M4+ESP versions, proto, WiFi, quota, link counters).
