// status_page.h — the UP-button status page (§18), pure logic.
//
// The 64x32 panel fits four 8px text lines, so the page alternates
// between two panels every few seconds. Pure C++17: builds the draw
// list from a telemetry snapshot; the renderer stays dumb.
#pragma once
#include <string>
#include <vector>

#include "tb_link/link.h"
#include "core/common.h"
#include "core/compose.h"

namespace m2 {

struct PageTelemetry {
    // M4 side
    std::string m4_version;
    uint32_t en_pulses = 0;
    uint32_t xfer_fails = 0;
    uint32_t stale_frames = 0;
    uint32_t free_ram = 0;
    // ESP side (0/"" = unknown)
    tl_link_state gate = TL_LINK_DOWN;
    std::string esp_semver;
    uint32_t esp_build = 0;
    uint16_t proto_major = 0, proto_minor = 0;
    uint8_t wifi_state = 0;
    int8_t rssi = 0;
    uint32_t ip = 0;
    uint16_t quota_rem = 0xFFFF;
    uint8_t http_code = 0;
    uint32_t heap_free = 0;
    uint16_t fetch_ok = 0, fetch_fail = 0;
};

// Draw list for one status page; `page` selects the alternating half.
void compose_status(int page, const PageTelemetry& t,
                    std::vector<DrawCmd>* out);

// 4-byte IP to dotted quad ("1.2.3.4").
std::string ip_string(uint32_t ip);

}  // namespace m2
