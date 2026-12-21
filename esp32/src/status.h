// status.h — shared telemetry the link task serves in STATUS (0x01)
// responses. Written by the fetch pipeline (core 0), read by the link
// task (core 1) under a spinlock. Pure device glue, not host-tested.
#pragma once

#include <cstdint>

#include "Arduino.h"
#include "link.h"

namespace dev {

struct Telemetry {
    uint8_t wifi_state = 0;       // 0 none, 1 associating, 2 has IP
    int8_t rssi = 0;
    uint8_t track_state = TL_ST_SEARCHING;
    uint8_t http_code = 0;        // 0 = last fetch OK
    uint32_t cfg_crc = 0;
    uint32_t uptime_s = 0;
    uint32_t heap_free = 0;
    uint16_t fetch_ok = 0, fetch_fail = 0;
    uint16_t quota_rem = 0xFFFF;  // 0xFFFF unknown
    uint16_t poll_next_s = 0;
    uint32_t ip = 0;              // 0 = none
    // fetch pipeline internals the link task needs for policy/patching
    double next_fetch_mono = 0;   // monotonic seconds when due (0 = idle)
    double last_fetch_mono = -1;  // last successful fetch (mono s)
    bool fetch_in_flight = false;
};

// Publish a fresh copy (fetch pipeline calls this).
void status_publish(const Telemetry& t);
// Snapshot-read (link task; bounded spinlock hold).
Telemetry status_read();

}  // namespace dev
