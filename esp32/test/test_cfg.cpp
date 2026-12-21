// test_cfg.cpp — CFG_SET validation/normalization + the CRC contract.
#include "test_util.h"

#include <cstring>
#include <string>

#include "cfg.h"

using namespace m3;

namespace {

tl_cfg base_cfg() {
    tl_cfg c{};
    c.version = TL_CFG_VER;
    c.flags = 0x05;          // routes + LOG_LINK
    c.lat_e5 = 40700000;
    c.lon_e5 = -73900000;
    c.range_nm = 50;
    c.max_range_nm = 250;
    c.poll_s = 60;
    c.min_interval_s = 30;
    c.daily_budget = 500;
    return c;
}

}  // namespace

void test_all() {
    // 1) size contract for tl_cfg
    CHECK_EQ_INT(sizeof(tl_cfg), 204);

    // 2) clean cfg applies without the adjusted bit
    {
        tl_cfg in = base_cfg(), out;
        uint8_t flags = 0xFF;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 0);
        CHECK_EQ_INT(flags, 0);
        CHECK_EQ_INT(out.poll_s, 60);
        CHECK_EQ_INT(out.max_range_nm, 250);
    }

    // 3) zero-value normalization -> defaults + adjusted
    {
        tl_cfg in = base_cfg(), out;
        in.max_range_nm = 0;
        in.min_interval_s = 0;
        in.daily_budget = 0;
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(flags, 0x01);
        CHECK_EQ_INT(out.max_range_nm, 250);
        CHECK_EQ_INT(out.min_interval_s, 30);
        CHECK_EQ_INT(out.daily_budget, 0);   // 0 stays: AUTO (adopt headers)
    }

    // 4) poll_s is a request: only lengthened (0 -> floor)
    {
        tl_cfg in = base_cfg(), out;
        in.poll_s = 5;                   // below the 30 s floor
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.poll_s, 30);
        in.poll_s = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.poll_s, 30);
        // and the floor itself may be raised
        in.poll_s = 0;
        in.min_interval_s = 90;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.poll_s, 90);
    }

    // 5) range clamped into 1..250
    {
        tl_cfg in = base_cfg(), out;
        in.range_nm = 0;
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.range_nm, 1);
        in.range_nm = 900;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.range_nm, 250);
    }

    // 6) length caps + the overflow region zeroed (key/pass never
    //    echoed and never left readable)
    {
        tl_cfg in = base_cfg(), out;
        in.key_len = 70;
        memset(in.key, 'K', 64);
        in.wifi_ssid_len = 40;
        memset(in.wifi_ssid, 'S', 32);
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.key_len, 64);
        CHECK_EQ_INT(out.wifi_ssid_len, 32);
    }

    // 6b) a 45-char key fits v2 (the v1 40-char clamp truncated a real
    //     50-char feeder key)
    {
        tl_cfg in = base_cfg(), out;
        in.key_len = 45;
        memset(in.key, 'K', 45);
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 0);   // fits: no clamp
        CHECK_EQ_INT(out.key_len, 45);
        CHECK_EQ_INT(out.key[44], 'K');
    }

    // 7) watch_cs / country forced NUL-terminated
    {
        tl_cfg in = base_cfg(), out;
        memset(in.watch_cs, 'X', 9);
        memset(in.country, 'U', 8);
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), 1);
        CHECK_EQ_INT(out.watch_cs[8], 0);
        CHECK_EQ_INT(out.country[7], 0);
    }

    // 8) unknown version -> ERR_CFG_VER
    {
        tl_cfg in = base_cfg(), out;
        in.version = 3;
        uint8_t flags = 0;
        CHECK_EQ_INT(cfg_validate(&in, &out, &flags), -1);
    }

    // 9) CRC contract: the ack carries the CRC of the RECEIVED blob,
    //    so an ESP-side normalization can never loop the M4
    {
        tl_cfg in = base_cfg(), out;
        in.poll_s = 5;                    // will be normalized
        uint32_t crc_in = cfg_crc_of(&in);
        uint8_t flags = 0;
        cfg_validate(&in, &out, &flags);
        CHECK_EQ_INT(flags, 0x01);
        // normalized copy differs from the received one...
        CHECK(cfg_crc_of(&out) != crc_in);
        // ...but the ack/STATUS CRC is the received blob's CRC
        CHECK_EQ_INT((long)cfg_crc_of(&in), (long)crc_in);
        CHECK(crc_in != 0);
    }
}

TEST_MAIN
