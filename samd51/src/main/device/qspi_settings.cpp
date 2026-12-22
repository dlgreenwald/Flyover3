// qspi_settings.cpp — the USB-drive settings + curation store.
//
// Structure follows the Adafruit TinyUSB msc_external_flash example
// exactly (Adafruit_SPIFlash block device -> Adafruit_USBD_MSC ->
// FatVolume on top), with the SdFat_Adafruit_Fork FatFormatter for
// the first-boot format (destroys old CIRCUITPY data — accepted,
// documented). The curation providers carry over the CP app's
// per-lookup file reads (typecache.py / layout.py / icons.py); core
// owns the fallback tables, so a failed or malformed read just
// answers false and the compiled-in data renders.
#include "qspi_settings.h"

#include <Arduino.h>
#include <Adafruit_SPIFlash.h>
#include <Adafruit_SleepyDog.h>
#include <Adafruit_TinyUSB.h>
#include <SdFat_Adafruit_Fork.h>

#include "ilog.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../core/icons.h"
#include "../core/nicknames.h"
#include "../core/typecache.h"
#include "../generated/tables.h"

namespace m2 {

namespace {

// ---- hardware: QSPI flash -> TinyUSB MSC -> FAT -------------------------
Adafruit_FlashTransport_QSPI g_flash_transport;
Adafruit_SPIFlash g_flash(&g_flash_transport);
Adafruit_USBD_MSC g_msc;
FatVolume g_fs;

constexpr uint32_t kSectorSize = 512;

static unsigned long g_msc_writes = 0;   // host-written sectors (diag)
static unsigned long g_msc_flushes = 0;  // host flush callbacks (diag)

int32_t msc_read_cb(uint32_t lba, void* buffer, uint32_t bufsize) {
    // readBlocks/writeBlocks include 4K sector caching internally
    return g_flash.readBlocks(lba, (uint8_t*)buffer, bufsize / kSectorSize)
               ? (int32_t)bufsize
               : -1;
}

int32_t msc_write_cb(uint32_t lba, uint8_t* buffer, uint32_t bufsize) {
    g_msc_writes += bufsize / 512;
    int32_t r = g_flash.writeBlocks(lba, (uint8_t*)buffer, bufsize / kSectorSize)
                    ? (int32_t)bufsize
                    : -1;
    // the device's SdFat caches FAT/dir sectors: without this, host
    // writes (settings.json edits!) stay invisible to the 15 s poll
    // until some later flush (paid on hardware 2026-12-21 — a BUDGET
    // edit never applied because the poll hashed the stale cache).
    // (Adafruit_SPIFlash's own sector cache needs no clear: its write()
    // path updates the cached sector with the host's data.)
    g_fs.cacheClear();
    return r;
}

void msc_flush_cb(void) {
    g_msc_flushes++;
    g_flash.syncBlocks();
    g_fs.cacheClear();    // force-refresh the FAT cache
}

// ---- runtime state -------------------------------------------------------
Settings g_settings;        // compiled-in defaults <- settings.json
bool g_flash_ok = false;
bool g_fat_ok = false;
int g_mount_fails = 0;      // the consecutive F3 mount failures
bool g_populated = false;
bool g_settings_ready = false;

// settings.json poll state (content-hash change detection)
constexpr double kDriveSettingsPollS = 15.0;
double g_next_poll_s = 0.0;
uint32_t g_hash = 0;
bool g_hash_valid = false;

// ---- small FS helpers ----------------------------------------------------
// Shared read window for per-lookup reads (largest real file is
// nicknames.txt at ~5-10KB; a bigger file is treated as malformed).
constexpr size_t kReadCap = 16 * 1024;
static char g_read_buf[kReadCap + 1];

bool read_file(const char* path, size_t* len) {
    File32 f;
    if (!f.open(&g_fs, path, O_RDONLY)) return false;
    uint32_t n = f.size();
    if (n == 0 || n > kReadCap) {
        f.close();
        return false;
    }
    int got = f.read(g_read_buf, (int)n);
    f.close();
    if (got <= 0) return false;
    g_read_buf[got] = 0;
    *len = (size_t)got;
    return true;
}
void seed_dir(const char* path) {
    if (g_fs.exists(path)) return;
    if (!g_fs.mkdir(path)) {
        // FatVolume carries no error state; the volume's structure
        // itself is the suspect (the cluster count, the FAT type)
        Log.printf("qspi: mkdir %s failed\n", path);
    }
}

void write_file(const char* path, const char* body, uint32_t n) {
    File32 f;
    unsigned long t0 = millis();
    if (!f.open(&g_fs, path, O_WRONLY | O_CREAT | O_TRUNC)) {
        Log.printf("qspi: writing %s failed (err=%d)\n", path,
                      (int)f.getError());
        return;
    }
    uint32_t got = f.write(body, n);
    bool closed = f.close();
    g_flash.syncBlocks();   // program the buffered writes NOW: without
                            // this the FatFs writes live only in the
                            // SPIFlash lib's RAM buffer and vanish at
                            // the power cycle (the missing-files bug)
    double dt = ((double)millis() - (double)t0) / 1000.0;
    if (got != n || !closed || dt > 1.0) {
        Log.printf("qspi: write %s: %lu/%lu bytes close=%d "
                      "TOOK %.2fs\n", path, (unsigned long)got,
                      (unsigned long)n, (int)closed, dt);
    }
    // NOTE matrix3: no Watchdog.reset here — the dog is fed once per
    // loop pass in main.cpp, so a wedged populate write still kills
    // the chip (§11). The loop steps ONE file per pass.
}

// FNV-1a 32-bit over the file bytes (change detection, no storage).
uint32_t content_hash(const char* p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) {
        h ^= (uint8_t)p[i];
        h *= 16777619u;
    }
    return h;
}

// ---- providers (per-lookup reads, the CP pattern) ------------------------

// types/<CODE>: raw file = display label. The caller validated the
// code (typecache_get); still guard the path pieces.
bool type_label_provider(const std::string& code, std::string* out) {
    if (!g_fat_ok || code.empty() || code.size() > 4) return false;
    char path[16];
    snprintf(path, sizeof(path), "/types/%s", code.c_str());
    size_t len;
    if (!read_file(path, &len)) return false;
    std::string label = strip(std::string(g_read_buf, len));
    if (label.empty()) return false;
    if (label.size() > kStateTypeLen - 1) label.resize(kStateTypeLen - 1);
    *out = label;
    return true;
}

// nicknames.txt: "CODE: Name" lines, '#' comments, first match wins
// per read (matrix/layout.py _nicknames, verbatim semantics).
bool nickname_provider(const std::string& code, std::string* out) {
    if (!g_fat_ok) return false;
    size_t len;
    if (!read_file("/nicknames.txt", &len)) return false;
    const char* b = g_read_buf;
    size_t n = len, i = 0;
    while (i < n) {
        size_t e = i;
        while (e < n && b[e] != '\n') ++e;
        // line = [i, e); trim both ends
        size_t s = i;
        size_t t = e;
        while (s < t && (b[s] == ' ' || b[s] == '\t' || b[s] == '\r')) ++s;
        while (t > s && (b[t - 1] == ' ' || b[t - 1] == '\t' ||
                         b[t - 1] == '\r'))
            --t;
        i = e < n ? e + 1 : n;
        if (s == t || b[s] == '#') continue;
        size_t colon = s;
        while (colon < t && b[colon] != ':') ++colon;
        if (colon == t) continue;
        std::string k = strip(std::string(b + s, colon - s));
        if (k != code) continue;
        std::string v = strip(std::string(b + colon + 1, t - colon - 1));
        if (v.empty()) return false;
        *out = v;
        return true;
    }
    return false;
}

// icons/<CODE>.bmp: an 8-bit indexed BMP (tools/icons_to_bmp.py's
// output — BITMAPINFOHEADER, palette BGRx, bottom-up rows, 4-byte
// stride). Index 0 = the background, 1.. = the art colors in the
// spec's palette order ('*'/'#'/'A'.. positional, matching the
// compiled-in tables). Fills the caller's IconBuf and returns a spec
// pointing into it (icons.h: valid until the next provider call).
bool icon_provider(const std::string& code, IconBuf* out) {
    if (!g_fat_ok || code.empty() || code.size() > 4) return false;
    char path[20];
    snprintf(path, sizeof(path), "/icons/%s.bmp", code.c_str());
    size_t len;
    if (!read_file(path, &len)) return false;

    const uint8_t* b = (const uint8_t*)g_read_buf;
    if (len < 54 || b[0] != 'B' || b[1] != 'M') return false;
    uint32_t off_bits;
    memcpy(&off_bits, b + 10, 4);
    uint32_t hdr_size, w32, dsize;
    int32_t h32;
    uint16_t planes, bpp;
    memcpy(&hdr_size, b + 14, 4);
    memcpy(&w32, b + 18, 4);
    memcpy(&h32, b + 22, 4);
    memcpy(&planes, b + 26, 2);
    memcpy(&bpp, b + 28, 2);
    memcpy(&dsize, b + 34, 4);
    if (hdr_size < 40 || bpp != 8 || planes != 1) return false;
    if (h32 < 0) return false;              // top-down BMPs unsupported
    if (w32 < 1 || w32 > 16 || h32 < 1 || h32 > 16) return false;
    if (off_bits < 54 || off_bits > len) return false;
    const int w = (int)w32, h = (int)h32;
    const size_t stride = ((size_t)w + 3) & ~(size_t)3;
    if (off_bits + stride * (size_t)h > len) return false;

    // palette: BGRx quads -> RGB entries; biClrUsed entries (0 = 256)
    uint32_t n_pal_u32;
    memcpy(&n_pal_u32, b + 46, 4);
    size_t n_pal = n_pal_u32 ? n_pal_u32 : 256;
    if (n_pal > kIconPaletteMax) n_pal = kIconPaletteMax;
    if (54 + n_pal * 4 > len) return false;
    for (size_t i = 0; i < n_pal; ++i) {
        const uint8_t* q = b + 54 + 4 * i;
        out->spec.palette[i].r = q[2];
        out->spec.palette[i].g = q[1];
        out->spec.palette[i].b = q[0];
    }

    // rows: bottom-up, palette index per pixel (0 = the background);
    // stored top-down in the IconBuf as the renderer's positional
    // chars: 0->'.', 1->'*', 2->'#', 3+->'A'.. (draw_icon_spec maps
    // these back to the palette slots)
    for (int r = 0; r < h; ++r) {
        const uint8_t* src = b + off_bits + (size_t)(h - 1 - r) * stride;
        for (int c = 0; c < w; ++c) {
            uint8_t idx = src[c];
            if (idx >= n_pal) return false;
            char ch;
            if (idx == 0) ch = '.';
            else if (idx == 1) ch = '*';
            else if (idx == 2) ch = '#';
            else if (idx < 29) ch = (char)('A' + idx - 3);
            else return false;
            out->rows[r * w + c] = ch;
        }
    }

    out->spec.w = (uint8_t)w;
    out->spec.h = (uint8_t)h;
    out->spec.palette_n = (uint8_t)n_pal;
    out->spec.rows = out->rows;
    return true;
}

// ---- README.txt (populated once; the on-drive documentation) -------------
#include "readme_txt.inc"
}  // namespace

// ---- boot trace hook (defined with the entry points, below) ---------------
void (*g_trace)(const char*) = nullptr;
void trace(const char* code) {
    // explicit flush: the CDC only drains via yield()/delay(); without
    // this the boot trace dies with the buffered bytes at every crash
    Log.println(code);
    Log.flush();
    if (g_trace) g_trace(code);
}

// ---- first-boot population ------------------------------------------------
// Triggered when /.populated is absent: a freshly formatted volume, or
// a volume whose population was interrupted (marker is written LAST),
// or a user explicitly resetting the shipped set. Re-writes the full
// shipped set idempotently (overwrite, not skip-if-exists) — a power
// cut mid-population can never stick as a half-populated state.
// The staged populate, ONE FILE TYPE AT A TIME (the BMP-populate boot
// hang is unsolved): stage 1 = the config files only (settings.json +
// .sample). Each stage gates on its own marker and writes it LAST, so
// a power cut mid-stage re-runs just that stage. Later stages (types,
// icons) come online as their forensics clear.
void populate_config() {
    Log.println("populating drive: config stage (2 files)");
    const std::string tpl = settings_template_json();
    Log.printf("config: settings.json (%u bytes)\n",
                  (unsigned)tpl.size());
    write_file("/settings.json", tpl.c_str(), (uint32_t)tpl.size());
    Log.printf("config: settings.json.sample (%u bytes)\n",
                  (unsigned)tpl.size());
    write_file("/settings.json.sample", tpl.c_str(), (uint32_t)tpl.size());
    trace("PMCFG stage-config-done");
    write_file("/.pop_cfg", "matrix3", 7);
    Log.println("populated drive: config stage done");
}

bool write_icon_bmp(int i, char* path_out) {
    (void)path_out;   // the caller only needs the completion signal
    static uint8_t bmp[768];
    const IconSpec& s = kIconData[i].spec;
    if (s.w < 1 || s.w > 16 || s.h < 1 || s.h > 16 ||
        s.palette_n < 1 || s.palette_n > kIconPaletteMax ||
        !s.rows || (int)strlen(s.rows) != s.w * s.h)
        return false;    // out-of-range spec: skip, reader falls back
    const int w = s.w, h = s.h;
    const size_t stride = ((size_t)w + 3) & ~(size_t)3;
    const uint32_t pal_bytes = 4u * s.palette_n;
    const uint32_t off_bits = 14 + 40 + pal_bytes;
    const uint32_t data_size = (uint32_t)(stride * h);
    const uint32_t file_size = off_bits + data_size;
    size_t o = 0;
    o += snprintf((char*)bmp, sizeof(bmp), "BM");
    uint32_t u32 = file_size;
    memcpy(bmp + o, &u32, 4); o += 4;
    memset(bmp + o, 0, 4); o += 4;                 // reserved
    u32 = off_bits; memcpy(bmp + o, &u32, 4); o += 4;
    u32 = 40; memcpy(bmp + o, &u32, 4); o += 4;    // biSize
    int32_t i32 = w; memcpy(bmp + o, &i32, 4); o += 4;
    i32 = h; memcpy(bmp + o, &i32, 4); o += 4;
    uint16_t u16 = 1; memcpy(bmp + o, &u16, 2); o += 2;  // planes
    u16 = 8; memcpy(bmp + o, &u16, 2); o += 2;           // bpp
    u32 = 0; memcpy(bmp + o, &u32, 4); o += 4;           // compression
    u32 = data_size; memcpy(bmp + o, &u32, 4); o += 4;
    i32 = 2835; memcpy(bmp + o, &i32, 4); o += 4;        // ppm x
    i32 = 2835; memcpy(bmp + o, &i32, 4); o += 4;        // ppm y
    u32 = s.palette_n; memcpy(bmp + o, &u32, 4); o += 4;
    u32 = 0; memcpy(bmp + o, &u32, 4); o += 4;
    for (int p = 0; p < s.palette_n; ++p) {
        bmp[o++] = s.palette[p].b;    // BGRx
        bmp[o++] = s.palette[p].g;
        bmp[o++] = s.palette[p].r;
        bmp[o++] = 0;
    }
    // the renderer's positional chars -> the palette indices:
    // '.'=0, '*'=1, '#'=2, 'A'..'Z'=3..
    auto idx_of = [](char ch) -> uint8_t {
        if (ch == '.') return 0;
        if (ch == '*') return 1;
        if (ch == '#') return 2;
        return (uint8_t)(ch - 'A' + 3);
    };
    for (int r = h - 1; r >= 0; --r) {   // BMP rows are bottom-up
        const char* src = s.rows + r * w;
        for (int c = 0; c < w; ++c)
            bmp[o++] = idx_of(src[c]);
        for (int pad = w; pad < (int)stride; ++pad) bmp[o++] = 0;
    }
    if (o != file_size) return false;
    {
        char path[24];
        snprintf(path, sizeof(path), "/icons/%s.bmp", kIconData[i].code);
        write_file(path, (const char*)bmp, file_size);
    }
    return true;
}

// ---- entry points ---------------------------------------------------------

void set_drive_trace(void (*fn)(const char*)) { g_trace = fn; }

// drive_begin: the PROVEN minimal shape (crlfe/matrixportal-m4-billboard
// setupFlash): flash init -> MSC -> re-attach. NOTHING else — the FAT
// mount, the population and the settings apply are deferred to the
// loop (the reference defers its FAT mount the same way), so the panel
// and serial are alive while any of it runs.
bool drive_begin() {
    if (g_flash_ok) return true;
    trace("F1 flash-init");
    if (!g_flash.begin()) {
        Log.println("qspi: flash init failed");
        return false;
    }

    trace("F2 usb-msc");
    g_msc.setID("Matrix3", "QSPI Flash", "1.0");
    g_msc.setReadWriteCallback(msc_read_cb, msc_write_cb, msc_flush_cb);
    g_msc.setCapacity(g_flash.size() / kSectorSize, kSectorSize);
    g_msc.setUnitReady(true);
    Log.println("msc:beginning");
    g_msc.begin();
    Log.println("msc:begun");
    if (TinyUSBDevice.mounted()) {
        Log.println("usb:detaching");
        TinyUSBDevice.detach();
        Log.println("usb:detached");
        delay(10);
        Log.println("usb:attaching");
        TinyUSBDevice.attach();
        Log.println("usb:attached");
    }
    g_flash_ok = true;
    return true;
}

// The deferred FS state machine, ONE FILE PER LOOP PASS (the
// incremental populate: the device renders between files, the
// watchdog feeds every pass, no burst ever blocks):
//   0 = idle/none this pass, 1 = progressed, 2 = FS ready
static bool g_pop_cfg = false;      // stage 1 done (settings.json)
static bool g_pop_types = false;    // stage 2 done (types/ + nicknames)
static bool g_pop_icons = false;    // stage 3 done (icons/*.bmp)
static int g_type_i = 0;            // the types stage's cursor
static int g_icon_i = 0;            // the icons stage's cursor
int drive_fs_step() {
    if (!g_flash_ok) return 0;
    if (!g_fat_ok) {
        // the FAT mount retries PASSIVELY, one g_fs.begin per pass:
        // the first attempt after a reboot can race the host's format
        // (the freshly written sectors settling), so the retry is the
        // recovery - but the failure is logged ONCE and the loop shows
        // FSERR while it persists (the noise was the old per-pass spam)
        if (!g_fs.begin(&g_flash)) {
            g_mount_fails++;
            if (g_mount_fails == 1) {
                Log.println("fs: mount failed; will retry passively "
                               "(format MATRIX3 from the host)");
            }
            return 1;          // retry the mount next pass
        }
        g_fat_ok = true;
        if (g_mount_fails > 0) {
            Log.printf("fs: mount recovered after %d attempts\n",
                          g_mount_fails);
        }
        g_mount_fails = 0;
        // The curation providers go live with the mount, not with the
        // populate stages: a pre-populated drive has /.populated (or
        // stage markers) and skips the stages forever — installing in
        // the stage-done branches left them unset on every later boot,
        // so the drive's icons/types/nicknames were never consulted.
        // The per-lookup reads are fail-safe: a missing file answers
        // false and the compiled-in tables render.
        set_type_label_provider(type_label_provider);
        set_nickname_provider(nickname_provider);
        set_icon_provider(icon_provider);
        // the /.populated marker (written LAST at seed time) is the
        // re-seed gate (SPEC §2): present = the whole shipped set is
        // on the drive, every stage skips forever
        if (g_fs.exists("/.populated")) {
            g_pop_cfg = g_pop_types = g_pop_icons = true;
            Log.println("qspi: /.populated present; stages skip");
        }
    }
    if (!g_pop_cfg) {
        // stage 1: the config files (one pass, two files)
        trace("F4 stage-config");
        Log.printf("markers: cfg=%d typ=%d icn=%d\n",
                      (int)g_fs.exists("/.pop_cfg"),
                      (int)g_fs.exists("/.pop_types"),
                      (int)g_fs.exists("/.pop_icons"));
        if (!g_fs.exists("/.pop_cfg")) populate_config();
        g_pop_cfg = true;
        return 1;
    }
    if (!g_pop_types) {
        // stage 2: ONE type file per pass; nicknames.txt last.
        // GATED on the stage marker: present = skip forever (the
        // files are already on the drive).
        if (g_fs.exists("/.pop_types")) {
            g_pop_types = true;
        } else {
            const int n_types =
                (int)(sizeof(kTypeData) / sizeof(kTypeData[0]));
            if (g_type_i == 0) {
                seed_dir("/types");
                Log.printf("populating drive: types (%d files, 1 per "
                              "pass)\n", n_types);
            }
            if (g_type_i < n_types) {
                char path[24];
                snprintf(path, sizeof(path), "/types/%s",
                         kTypeData[g_type_i].code);
                write_file(path, kTypeData[g_type_i].label,
                           (uint32_t)strlen(kTypeData[g_type_i].label));
                ++g_type_i;
                return 1;      // one file this pass; the rest next pass
            }
            // all types written: nicknames.txt (the provider reads it
            // per lookup), then the stage marker
            static char nick[4096];
            size_t no = 0;
            const int n_nicks =
                (int)(sizeof(kNicknameData) / sizeof(kNicknameData[0]));
            for (int i = 0; i < n_nicks && no < sizeof(nick) - 24; ++i) {
                int w = snprintf(nick + no, sizeof(nick) - no,
                                 "%s: %s\n", kNicknameData[i].code,
                                 kNicknameData[i].label);
                no += (size_t)w;
            }
            write_file("/nicknames.txt", nick, (uint32_t)no);
            Log.printf("nicknames.txt: %u bytes\n", (unsigned)no);
            trace("PMTYP stage-types-done");
            write_file("/.pop_types", "matrix3", 7);
            Log.println("populated drive: types done (incremental)");
            g_pop_types = true;
        }
    }
    if (!g_pop_icons) {
        // stage 3: ONE icon BMP per pass. GATED on the stage marker.
        if (g_fs.exists("/.pop_icons")) {
            g_pop_icons = true;
        } else {
            // stage 3: ONE icon BMP per pass
            const int n_icons =
                (int)(sizeof(kIconData) / sizeof(kIconData[0]));
            if (g_icon_i == 0) {
                seed_dir("/icons");
                Log.printf("populating drive: icons (%d files, 1 per "
                              "pass)\n", n_icons - kIconBuiltinN);
            }
            if (kIconBuiltinN + g_icon_i < n_icons) {
                char path[24];
                write_icon_bmp(kIconBuiltinN + g_icon_i, path);
                ++g_icon_i;
                return 1;      // one BMP this pass
            }
            // the stage's files done: the README, then the marker
            write_file("/README.txt", kDriveReadme,
                       (uint32_t)strlen(kDriveReadme));
            trace("PMICON stage-icons-done");
            write_file("/.pop_icons", "matrix3", 7);
            Log.println("populated drive: icons done (incremental)");
            g_pop_icons = true;
            // the shipped set is complete: /.populated LAST (§2) so a
            // power cut mid-populate re-runs the stages idempotently
            write_file("/.populated", "matrix3", 7);
        }
    }
    if (!g_settings_ready) {
        g_settings_ready = true;
        // the settings READ: the reads never hung - the burst populate
        // did. The settings.json lands via the config stage.
        size_t len;
        if (read_file("/settings.json", &len)) {
            std::string err;
            std::string text(g_read_buf, len);
            if (g_settings.apply_json(text, &err)) {
                g_hash = content_hash(g_read_buf, len);
                g_hash_valid = true;
                Log.println("settings.json: applied");
            } else {
                Log.printf("settings.json: %s (compiled-in defaults "
                              "in force)\n", err.c_str());
            }
        } else {
            Log.println("settings.json: unreadable (compiled-in "
                           "defaults in force)");
        }
    }
    return 2;
}

bool drive_fs_failed() {
    return g_flash_ok && g_mount_fails >= 3;
}

// the populate's progress as a 0..1 fraction (the Starting bar):
// 2 config files + 396 types + 1 nicknames + 234 icons + 1 README
float drive_fs_progress() {
    if (!g_fat_ok) return 0.0f;
    if (g_pop_cfg && g_pop_types && g_pop_icons) return 1.0f;
    const float total = 634.0f;
    float done = 0.0f;
    if (g_pop_cfg) done += 2.0f;
    done += (float)g_type_i;
    if (g_pop_types) done += 1.0f;
    done += (float)g_icon_i;
    if (g_pop_icons) done += 1.0f;
    return done / total;
}

void drive_task() {
    if (g_flash_ok) TinyUSBDevice.task();
}

Settings& drive_settings() { return g_settings; }

// The 15s settings.json poll. Classification (matrix3, SPEC §3.1):
// every key applies LIVE through CFG_SET — nothing reboots the device.
//   0   no change
//   1   a CFG-affecting key changed (everything but DEBUG_BAR)
//       -> the caller recomputes + pushes CFG_SET
//   2   only DEBUG_BAR changed -> the caller applies it locally
//   3   both
//  -1   unreadable or malformed (previous settings stay; *err = why;
//       retried on the next cycle)
int drive_settings_poll(std::string* err) {
    if (err) err->clear();
    if (!g_flash_ok) return 0;
    const double now = (double)millis() / 1000.0;
    if (now < g_next_poll_s) return 0;
    g_next_poll_s = now + kDriveSettingsPollS;

    size_t len;
    if (!read_file("/settings.json", &len)) {
        if (err) *err = "settings.json: unreadable (previous settings "
                        "stay; retrying next cycle)";
        return -1;
    }
    const uint32_t h = content_hash(g_read_buf, len);
    // TEMP instrument: the poll's view of the file, every cycle
    Log.printf("settings poll: len=%u hash=%08lx%s\n", (unsigned)len,
               (unsigned)h, (g_hash_valid && h == g_hash) ? " (same)"
                                                          : " (changed)");
    if (g_hash_valid && h == g_hash) return 0;
    g_hash = h;

    // scratch copy: a malformed document leaves the live view alone
    Settings scratch = g_settings;
    std::string apply_err;
    std::string text(g_read_buf, len);
    if (!scratch.apply_json(text, &apply_err)) {
        g_hash_valid = false;   // re-validate when the file is fixed
        if (err) *err = "settings.json: " + apply_err;
        Log.printf("settings.json rejected: %s\n", apply_err.c_str());
        return -1;
    }
    g_hash_valid = true;

    // key_changed and debugbar_changed classify separately: any
    // CFG-affecting change (WIFI creds, API key, LAT/LON, radii,
    // BUDGET, MIN_INTERVAL, COUNTRY) marks the whole cfg dirty;
    // DEBUG_BAR is M4-local and applies immediately
    const bool key_changed = scratch.api_key() != g_settings.api_key();
    bool cfg_changed = key_changed;
    bool debugbar_changed = false;
    if (scratch.wifi_ssid() != g_settings.wifi_ssid() ||
        scratch.wifi_password() != g_settings.wifi_password() ||
        scratch.country() != g_settings.country() ||
        scratch.lat() != g_settings.lat() ||
        scratch.lon() != g_settings.lon() ||
        scratch.radius_nm() != g_settings.radius_nm() ||
        scratch.max_radius_nm() != g_settings.max_radius_nm() ||
        scratch.budget() != g_settings.budget() ||
        scratch.min_interval() != g_settings.min_interval())
        cfg_changed = true;
    if (scratch.debug_bar() != g_settings.debug_bar())
        debugbar_changed = true;

    if (!cfg_changed && !debugbar_changed) return 0;

    g_settings = scratch;
    if (cfg_changed) Log.println("settings.json: cfg change -> CFG_SET");
    if (debugbar_changed)
        Log.printf("settings.json: DEBUG_BAR -> %d\n",
                      (int)g_settings.debug_bar());
    return (cfg_changed ? 1 : 0) | (debugbar_changed ? 2 : 0);
}

}  // namespace m2
