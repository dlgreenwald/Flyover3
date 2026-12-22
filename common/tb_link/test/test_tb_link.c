/* test_tb_link.c — host-native framing/CRC/struct-size tests (SPEC.md §5, §8). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../link.h"
#include "../crc32.h"

#define CHECK(e) do { if (!(e)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #e); return 1; } } while (0)

int main(void) {
    /* struct size contract */
    CHECK(sizeof(tl_hdr) == 8);
    CHECK(sizeof(tl_hello_resp) == 64);
    CHECK(sizeof(tl_status_req) == 24);
    CHECK(sizeof(tl_status_resp) == 60);
    CHECK(sizeof(tl_cfg) == 204);
    CHECK(sizeof(tl_cfg_ack) == 8);
    CHECK(sizeof(tl_track_data) == 164);  /* query_range_nm10 + reserved2 */
    CHECK(sizeof(tl_log_req) == 4);
    CHECK(sizeof(tl_log_hdr) == 8);
    CHECK(sizeof(tl_log_rec) == 193);

    /* CRC-32 known vectors */
    CHECK(tl_crc32((const uint8_t *)"", 0) == 0x00000000u);
    CHECK(tl_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);
    CHECK(tl_crc32((const uint8_t *)"The quick brown fox jumps over the lazy dog", 43)
          == 0x414FA339u);

    /* encode/decode roundtrip */
    uint8_t frame[TL_FRAME_SIZE];
    memset(frame, 0xAA, sizeof(frame));
    tl_track_data td;
    memset(&td, 0, sizeof(td));
    td.state = TL_ST_TRACKING;
    td.seq = 42;
    td.hex = 0xA12345u;
    td.alt_ft = 35000;
    strcpy(td.callsign, "UAL123");
    td.flags = TL_F_HAS_CARRIER | TL_F_ROUTE_KNOWN;
    int n = tl_frame_encode(frame, sizeof(frame), TL_R(TL_T_TRACK_GET), TL_S_OK, 7, &td, sizeof(td));
    CHECK(n == (int)TL_FRAME_SIZE);

    tl_hdr h; const uint8_t *pl; uint16_t pl_len;
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == 0);
    CHECK(h.magic[0] == 'T' && h.magic[1] == 'L');
    CHECK(h.type == TL_R(TL_T_TRACK_GET));
    CHECK(h.status == TL_S_OK);
    CHECK(h.seq == 7);
    CHECK(pl_len == sizeof(td));
    CHECK(memcmp(pl, &td, sizeof(td)) == 0);
    /* padding ignored: tail is zeroed */
    for (size_t i = TL_HDR_SIZE + pl_len + TL_CRC_SIZE; i < TL_FRAME_SIZE; i++)
        CHECK(frame[i] == 0x00);

    /* bad magic */
    frame[0] = 'X';
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == TL_S_ERR_FRAMING);
    frame[0] = 'T'; frame[1] = 'L';

    /* bad length */
    frame[6] = 0xFF; frame[7] = 0xFF;
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == TL_S_ERR_FRAMING);
    frame[6] = (uint8_t)(sizeof(td) & 0xFF); frame[7] = 0;

    /* crc corruption */
    frame[TL_HDR_SIZE] ^= 0x01;
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == TL_S_ERR_CRC);
    frame[TL_HDR_SIZE] ^= 0x01;

    /* all-zero and all-0xFF fail the magic check */
    memset(frame, 0x00, sizeof(frame));
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == TL_S_ERR_FRAMING);
    memset(frame, 0xFF, sizeof(frame));
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == TL_S_ERR_FRAMING);

    /* empty payload (HELLO / TRACK_REFRESH) */
    CHECK(tl_frame_encode(frame, sizeof(frame), TL_T_HELLO, TL_S_OK, 1, NULL, 0)
          == (int)TL_FRAME_SIZE);
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == 0);
    CHECK(h.type == TL_T_HELLO && h.len == 0 && pl_len == 0);

    /* max payload */
    static uint8_t big[TL_MAX_PAYLOAD];
    memset(big, 0x5A, sizeof(big));
    CHECK(tl_frame_encode(frame, sizeof(frame), TL_T_LOG_GET, TL_S_OK, 2, big, TL_MAX_PAYLOAD)
          == (int)TL_FRAME_SIZE);
    CHECK(tl_frame_decode(frame, sizeof(frame), &h, &pl, &pl_len) == 0);
    CHECK(pl_len == TL_MAX_PAYLOAD);
    /* oversize rejected by encode */
    CHECK(tl_frame_encode(frame, sizeof(frame), TL_T_LOG_GET, TL_S_OK, 2, big, TL_MAX_PAYLOAD + 1)
          == -1);

    /* too-small buffer */
    uint8_t small[TL_HDR_SIZE];
    CHECK(tl_frame_encode(small, sizeof(small), TL_T_HELLO, TL_S_OK, 1, NULL, 0) == -1);

    /* cfg: key never NUL-terminated beyond len, sentinels */
    tl_cfg cfg; memset(&cfg, 0, sizeof(cfg));
    cfg.version = TL_CFG_VER;
    cfg.lat_e5 = -12233; cfg.lon_e5 = 47610;
    cfg.daily_budget = 500; cfg.range_nm = 10; cfg.poll_s = 30;
    memcpy(cfg.key, "K", 1); cfg.key_len = 1;
    CHECK(cfg.key[1] == 0);

    printf("tb_link: all tests passed\n");
    return 0;
}
