// qspi_settings.h — the USB-drive settings + curation store (device).
//
// The 2MB QSPI flash is mounted as a TinyUSB MSC USB drive with a FAT
// volume on top (the proven Adafruit pattern: msc_external_flash +
// SdFat_Adafruit_Fork). The drive carries everything the user edits:
//
//   settings.json   provisioned keys (core/settings.h; the template
//                   is settings_template_json() at the compiled-in
//                   defaults)
//   README.txt      the key/format documentation (written at seed time)
//   types/<CODE>    raw file = display-label override
//   icons/<CODE>.bmp the 8-bit indexed BMP icon per operator code
//   nicknames.txt   "CODE: Name" lines, '#' comments
//   .populated      seed marker, written LAST (absent = re-seed)
//
// matrix3 deltas vs matrix2: a settings change NEVER reboots — the
// poll classifies it and the app pushes CFG_SET (only DEBUG_BAR is
// M4-local, and it too applies live). All three curation providers
// (types / nicknames / icons) install per-lookup drive reads.
#pragma once

#include <string>

#include "../core/settings.h"

namespace m2 {

// Mount the flash, register the MSC device, mount FAT (fresh format
// on first boot), seed settings.json + README.txt + the curation
// dirs when absent, apply settings.json into the runtime view and
// install the three FS-first provider hooks. Returns false when the
// flash/FAT layer failed hard (caller notes + resets).
bool drive_begin();

// One TinyUSB device-task pass (MSC + CDC serviced). Call per
// loop() pass so USB traffic and FS access stay single-threaded.
void drive_task();

// The deferred FS state machine, ONE step per loop pass (the crlfe
// reference defers its FAT mount the same way): mount -> populate ->
// settings apply, with each phase traced + fed. Returns the step's
// progress: 0 none, 1 progressed, 2 FS fully ready.
int drive_fs_step();

// true when the FAT mount has failed on every pass so far (the device
// is up and displaying; the drive needs a host-side format)
bool drive_fs_failed();

// the populate's progress as a 0..1 fraction (the Starting bar)
float drive_fs_progress();

// The merged runtime view: compiled-in defaults <- settings.json.
Settings& drive_settings();

// Re-read settings.json at most every kDriveSettingsPollS (15s);
// a content-hash change applies + classifies (matrix3: no reboots —
// CFG-affecting changes go out as CFG_SET):
//   0   no change
//   1   a CFG-affecting key changed -> caller recomputes + pushes CFG_SET
//   2   only DEBUG_BAR changed -> caller applies it locally
//   3   both
//  -1   unreadable or malformed (previous settings stay; *err = why;
//       retried on the next cycle)
int drive_settings_poll(std::string* err);

// Boot trace hook: main.cpp installs it (panel stage codes) so a hang
// in the drive phase is visible on the matrix; each trace call also
// feeds the watchdog inside qspi_settings.cpp.
void set_drive_trace(void (*fn)(const char*));

}  // namespace m2
