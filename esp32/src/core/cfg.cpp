// cfg.cpp — CFG_SET validation + normalization (see cfg.h).
#include "cfg.h"

#include <cstring>

namespace m3 {

static void cstr_terminate(uint8_t* field, size_t cap, bool* adjusted) {
    if (field[cap - 1] != 0) {
        field[cap - 1] = 0;
        *adjusted = true;
    }
}

int cfg_validate(const tl_cfg* in, tl_cfg* out, uint8_t* ack_flags) {
    if (!in || !out) return -1;
    if (in->version != TL_CFG_VER) return -1;
    *out = *in;
    bool adj = false;

    if (out->max_range_nm == 0) {
        out->max_range_nm = 250;
        adj = true;
    }
    if (out->min_interval_s == 0) {
        out->min_interval_s = 30;
        adj = true;
    }
    if (out->daily_budget == 0) {
        out->daily_budget = 500;
        adj = true;
    }
    uint16_t range = out->range_nm;
    uint16_t range0 = range;
    if (range < 1) range = 1;
    if (range > 250) range = 250;
    if (range != range0) {
        out->range_nm = range;
        adj = true;
    }
    // poll_s is a request: clamp to the (normalized) pacing floor;
    // 0 means "as fast as the floor allows"
    uint16_t poll = out->poll_s == 0 ? out->min_interval_s : out->poll_s;
    if (poll < out->min_interval_s) poll = out->min_interval_s;
    if (poll != out->poll_s) {
        out->poll_s = poll;
        adj = true;
    }

    // length caps: truncate + zero the overflow region (the key and the
    // wifi password are NEVER echoed; this also keeps the NVS blob
    // from carrying readable overflow bytes)
    if (out->key_len > 64) {
        memset(out->key + 64, 0, sizeof(out->key) - 64);
        out->key_len = 64;
        adj = true;
    }
    if (out->wifi_ssid_len > 32) {
        memset(out->wifi_ssid + 32, 0, sizeof(out->wifi_ssid) - 32);
        out->wifi_ssid_len = 32;
        adj = true;
    }
    if (out->wifi_pass_len > 64) {
        memset(out->wifi_pass + 64, 0, sizeof(out->wifi_pass) - 64);
        out->wifi_pass_len = 64;
        adj = true;
    }
    cstr_terminate(out->watch_cs, sizeof(out->watch_cs), &adj);
    cstr_terminate((uint8_t*)out->country, sizeof(out->country), &adj);

    if (ack_flags) *ack_flags = adj ? 0x01 : 0x00;
    return adj ? 1 : 0;
}

uint32_t cfg_crc_of(const tl_cfg* blob) {
    return blob ? tl_crc32((const uint8_t*)blob, sizeof(tl_cfg)) : 0;
}

}  // namespace m3
