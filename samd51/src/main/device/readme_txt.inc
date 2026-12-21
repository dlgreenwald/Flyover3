// README.txt written at seed time (the on-drive documentation).
const char* kDriveReadme = R"txt(MATRIX3 SETTINGS DRIVE
=====================

This drive is the device's 2MB QSPI flash. The first boot formatted
this flash fresh, which erased any previous CIRCUITPY contents.

POPULATION RULE: the shipped files (settings.json, .sample, README.txt,
types/, icons/, nicknames.txt) were written ONCE, at first boot; the
".populated" marker was written LAST. The firmware never re-creates
files you delete or overwrite. Deleting the marker file re-writes the
shipped set on the NEXT boot (your own added files are kept, but edits
to shipped files are restored to the compiled-in contents).

settings.json
-------------
Flat JSON, no comments. Unknown keys are ignored; a malformed file or
an out-of-range value keeps the previous setting (a bad edit can never
break the boot). settings.json.sample is the pristine reference copy;
copy it over settings.json to start over. Deleting settings.json alone
does NOT recreate it -- the device then runs on its compiled-in
defaults until you copy the sample (or delete the marker).

  WIFI_SSID        WiFi network name
  WIFI_PASSWORD    WiFi password
  API_KEY          adsb.lol feeder key (optional; absent = anonymous)
  LAT              observer latitude, degrees
  LON              observer longitude, degrees
  RADIUS_NM        base search radius, nmi (1..250)
  MAX_RADIUS_NM    widening ceiling, nmi
  BUDGET           daily API request budget (default 500)
  MIN_INTERVAL     pacing floor, seconds
  COUNTRY          observer ISO country code
  DEBUG_BAR        1/true = 20px countdown bar (this device only)

The device re-reads this file every ~15s. EVERY key applies LIVE: a
changed value is pushed to the ESP32 co-processor over the link
(CFG_SET) and takes effect immediately -- nothing reboots the device.
DEBUG_BAR is applied on the display device itself.

Curation overrides (all optional)
---------------------------------
Missing or unreadable files are never an error: the data compiled into
the firmware answers instead.

types/<CODE>  (e.g. types/B738)
    Raw text file: the display label for an ICAO aircraft type code.
    Whitespace is trimmed. Longer than 47 characters is truncated.

nicknames.txt
    One entry per line, "CODE: Name", e.g.
        A400: Airbus Atlas
    Lines starting with '#' are comments. First match wins.

icons/<CODE>.bmp  (e.g. icons/AAL)
    8-bit indexed BMP, up to 16x16: BITMAPINFOHEADER, one plane,
    8bpp, palette index 0 = background/transparent, art in indexes
    1, 2, ... (the same format the firmware writes from its compiled
    table at seed time).

Workflow
--------
1. Plug the device into USB (it is already mounted while running).
2. Edit settings.json / copy curation files.
3. Eject the drive safely (writes are synced to flash on flush).
)txt";
