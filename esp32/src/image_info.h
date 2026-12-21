// image_info.h — HELLO_RESP version fields, sourced from the running
// image (esp_app_desc) plus the generated version header, computed
// once at boot. The image size walks the app's segment headers out of
// flash (reads only — the link task never touches flash).
#pragma once

#include <stdint.h>

#include "link.h"

namespace dev {

struct ImageInfo {
    uint16_t proto_major = TL_PROTO_MAJOR;
    uint16_t proto_minor = TL_PROTO_MINOR;
    uint32_t caps = TL_CAP_QUOTA | TL_CAP_ROUTES | TL_CAP_TRACK_REFRESH |
                    TL_CAP_LOG | TL_CAP_CARRIER;   // no CAP_TYPE_LABEL
    char fw_semver[24] = TL_ESP_VERSION;
    uint32_t build_id = TL_ESP_BUILD_ID_EXPECTED;
    uint32_t image_sha_prefix = 0;
    uint32_t compile_epoch = TL_COMPILE_EPOCH;
    uint32_t image_size = 0;
    uint8_t hw_rev = 0;
};

const ImageInfo& image_info();

}  // namespace dev
