// status_page.cpp — the UP-button status page (§18), pure logic.
#include "status_page.h"

#include <cstdio>

namespace m2 {

std::string ip_string(uint32_t ip) {
    if (ip == 0) return "-";
    char buf[20];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", ip & 0xFF, (ip >> 8) & 0xFF,
             (ip >> 16) & 0xFF, (ip >> 24) & 0xFF);
    return buf;
}

static void line(std::vector<DrawCmd>* out, const std::string& s, int y,
                 RGB color = kFg) {
    DrawCmd c;
    c.kind = DrawCmd::Kind::Text;
    snprintf(c.text, sizeof(c.text), "%s", s.c_str());
    c.x = 0;
    c.y = y;
    c.color = color;
    out->push_back(c);
}

static const char* gate_name(tl_link_state g) {
    switch (g) {
        case TL_LINK_OK: return "OK";
        case TL_LINK_TOO_OLD: return "OLD";
        case TL_LINK_INCOMPATIBLE: return "PROTO!";
        case TL_LINK_NOT_TL: return "WRONGFW";
        default: return "NOESP";
    }
}

static const char* wifi_name(uint8_t w) {
    switch (w) {
        case 1: return "ASSOC";
        case 2: return "WIFI";
        default: return "NONE";
    }
}

void compose_status(int page, const PageTelemetry& t,
                    std::vector<DrawCmd>* out) {
    out->clear();
    char buf[48];
    if ((page & 1) == 0) {
        snprintf(buf, sizeof(buf), "M4 %s", t.m4_version.c_str());
        line(out, buf, 0);
        snprintf(buf, sizeof(buf), "ESP %.10s %lu", t.esp_semver.c_str(),
                 (unsigned long)t.esp_build);
        line(out, buf, 8);
        snprintf(buf, sizeof(buf), "P %u.%u %s", t.proto_major,
                 t.proto_minor, gate_name(t.gate));
        line(out, buf, 16,
             t.gate == TL_LINK_OK ? kGreen : kRed);
        snprintf(buf, sizeof(buf), "%s %d %s", wifi_name(t.wifi_state),
                 (int)t.rssi, ip_string(t.ip).c_str());
        line(out, buf, 24);
    } else {
        snprintf(buf, sizeof(buf), "Q %s H %lu",
                 t.quota_rem == 0xFFFF ? "-"
                                       : std::to_string(t.quota_rem).c_str(),
                 (unsigned long)t.heap_free);
        line(out, buf, 0);
        snprintf(buf, sizeof(buf), "HTTP %u %lu/%lu", t.http_code,
                 (unsigned long)t.fetch_ok, (unsigned long)t.fetch_fail);
        line(out, buf, 8, t.http_code ? kRed : kGreen);
        snprintf(buf, sizeof(buf), "RAM %lu", (unsigned long)t.free_ram);
        line(out, buf, 16);
        snprintf(buf, sizeof(buf), "LNK f%lu s%lu p%lu",
                 (unsigned long)t.xfer_fails, (unsigned long)t.stale_frames,
                 (unsigned long)t.en_pulses);
        line(out, buf, 24);
    }
}

}  // namespace m2
