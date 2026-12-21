// image_info.cpp — see image_info.h.
//
// fw_semver / build_id / compile_epoch come from common/version.h
// (generated pre-build from matrix3/VERSION — not hand-maintained);
// the app ELF SHA prefix and the image size come from the running
// image itself. The Arduino core's app_desc "version" field reflects
// the Arduino core's own version stamp, not this project's — using it
// verbatim would pollute fw_semver, so the generated header wins.
#include "image_info.h"

#include <cstdio>
#include <cstring>

#include "esp_ota_ops.h"

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
#include <esp_app_desc.h>
#endif

namespace dev {

namespace {

// Walk the app image's segment headers (reads only) and return the
// image size in bytes: 8-byte image header + per-segment (8-byte
// segment header + data), plus the 32-byte SHA appendage esptool
// writes. 0 when the walk fails (field is cosmetic).
uint32_t image_size_walk() {
    const esp_partition_t* part = esp_ota_get_running_partition();
    if (!part) return 0;
    uint8_t hdr[8];
    uint32_t off = 0;
    if (esp_partition_read(part, 0, hdr, sizeof(hdr)) != ESP_OK) return 0;
    if (hdr[0] != 0xE9) return 0;              // not an image
    int segs = hdr[1];
    if (segs <= 0 || segs > 24) return 0;
    off = 8;
    for (int s = 0; s < segs; ++s) {
        if (esp_partition_read(part, off, hdr, sizeof(hdr)) != ESP_OK)
            return 0;
        uint32_t dlen = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
                        ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
        off += 8 + dlen;
    }
    return off + 32;   // + the appended SHA256 (merged.bin carries it)
}

}  // namespace

const ImageInfo& image_info() {
    static ImageInfo info;
    static bool init = false;
    if (init) return info;
    init = true;

    const esp_partition_t* part = esp_ota_get_running_partition();
    static esp_app_desc_t desc;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    const esp_app_desc_t* d = esp_app_get_description();
    if (d) desc = *d;
#else
    if (part && esp_ota_get_partition_description(part, &desc) != ESP_OK)
        memset(&desc, 0, sizeof(desc));
#endif
    // app_elf_sha256 is a 64-char lowercase hex string (65 with NUL)
    {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = desc.app_elf_sha256[i];
            int nib = 0;
            if (c >= '0' && c <= '9') nib = c - '0';
            else if (c >= 'a' && c <= 'f') nib = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') nib = c - 'A' + 10;
            else break;
            v = (v << 4) | (uint32_t)nib;
        }
        info.image_sha_prefix = v;   // big-endian: reads as the SHA prefix
    }
    info.image_size = image_size_walk();
    return info;
}

}  // namespace dev
