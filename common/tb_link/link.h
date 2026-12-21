/* link.h — the two-chip transport contract (SPEC.md). Shared verbatim by
 * the SAMD51 master and the ESP32 slave; must also compile host-native
 * for the framing tests. No Arduino/IDF includes. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- physical layer ---- */
#define TL_FRAME_SIZE   4128u   /* every transaction, both directions */
#define TL_MAX_PAYLOAD  4116u   /* TL_FRAME_SIZE - header - crc */
#define TL_HDR_SIZE     8u
#define TL_CRC_SIZE     4u

/* ---- protocol version (from common/version.h, both sides) ---- */
#include "../version.h"

/* ---- request types (response = type | 0x80) ---- */
#define TL_T_NOP            0x00u
#define TL_T_STATUS         0x01u
#define TL_T_SETUP          0x06u   /* reserved, not built */
#define TL_T_CFG_SET        0x10u
#define TL_T_TRACK_GET      0x20u
#define TL_T_TRACK_REFRESH  0x22u
#define TL_T_LOG_GET        0x30u
#define TL_T_HELLO          0x7Fu

#define TL_R(x) ((x) | 0x80u)       /* response type for request x */

/* ---- status codes ---- */
#define TL_S_OK            0x00u
#define TL_S_ERR_CRC       0x01u
#define TL_S_ERR_FRAMING   0x02u
#define TL_S_ERR_TYPE      0x03u
#define TL_S_ERR_NOT_READY 0x04u
#define TL_S_ERR_STALE     0x05u
#define TL_S_ERR_INDEX     0x06u
#define TL_S_ERR_LEN       0x07u
#define TL_S_ERR_DECODE    0x08u
#define TL_S_ERR_NO_MEMORY 0x09u
#define TL_S_ERR_OFFSET    0x0Au
#define TL_S_ERR_CFG_VER   0x0Bu
#define TL_S_ERR_UNSUPPORTED 0x0Cu

/* ---- capability bits ---- */
#define TL_CAP_QUOTA       (1u << 0)
#define TL_CAP_ROUTES      (1u << 1)
#define TL_CAP_TRACK_REFRESH (1u << 2)
#define TL_CAP_LOG         (1u << 3)
#define TL_CAP_CARRIER     (1u << 4)

/* ---- compatibility gate ---- */
typedef enum {
    TL_LINK_DOWN = 0,      /* no reply or garbage */
    TL_LINK_NOT_TL,        /* framed but ERR_TYPE: wrong firmware */
    TL_LINK_INCOMPATIBLE,  /* proto_major mismatch */
    TL_LINK_TOO_OLD,       /* minor or caps short */
    TL_LINK_OK
} tl_link_state;

/* ---- framing header ---- */
typedef struct __attribute__((packed)) {
    char    magic[2];   /* 'T','L' */
    uint8_t type;
    uint8_t status;
    uint16_t seq;       /* LE */
    uint16_t len;       /* LE, 0..TL_MAX_PAYLOAD */
} tl_hdr;

/* ---- HELLO_RESP (0xFF), 64 bytes, FROZEN ---- */
typedef struct __attribute__((packed)) {
    uint16_t proto_major;
    uint16_t proto_minor;
    uint32_t caps;
    char     fw_semver[24];
    uint32_t build_id;        /* YYYYMMDD*100 + seq */
    uint32_t image_sha_prefix;
    uint32_t compile_epoch;
    uint32_t image_size;
    uint8_t  hw_rev;
    uint8_t  reserved[15];
} tl_hello_resp;

/* ---- STATUS request, 24 bytes, informational ---- */
typedef struct __attribute__((packed)) {
    uint32_t uptime_s;
    uint8_t  display_state;
    uint8_t  brightness;
    uint8_t  reserved[2];
    uint32_t free_ram;
    uint16_t last_track_seq;
    uint8_t  reserved2[10];
} tl_status_req;

/* ---- STATUS response, 60 bytes ---- */
typedef struct __attribute__((packed)) {
    uint8_t  wifi_state;      /* 0 none, 1 associating, 2 has IP */
    int8_t   rssi;
    uint8_t  track_state;     /* tl_track_state */
    uint8_t  last_http_code;  /* 0 = last fetch OK */
    uint32_t cfg_crc;
    uint32_t uptime_s;
    uint32_t heap_free;
    uint16_t fetch_ok;
    uint16_t fetch_fail;
    uint16_t quota_rem;       /* 0xFFFF unknown */
    uint16_t poll_next_s;
    uint16_t log_pending;
    uint16_t log_dropped;
    uint32_t log_next_seq;
    uint16_t proto_major;
    uint16_t proto_minor;
    uint32_t build_id;
    uint32_t ip;              /* 0 = none */
    char     fw_semver[16];
} tl_status_resp;

/* ---- track states (STATUS.track_state / TRACK_DATA.state) ---- */
typedef enum {
    TL_ST_NONE = 0,
    TL_ST_SEARCHING,
    TL_ST_TRACKING,
    TL_ST_STALE,
    TL_ST_NO_ROUTE,
    TL_ST_NO_WIFI,
    TL_ST_QUOTA,
    TL_ST_AUTH,
    TL_ST_HTTP
} tl_track_state;

/* ---- CFG_SET (0x10), 204 bytes ---- */
#define TL_CFG_VER 2u
typedef struct __attribute__((packed)) {
    uint8_t  version;         /* TL_CFG_VER */
    uint8_t  flags;           /* bit0 routes, bit1 on-ground, bit2 LOG_LINK */
    char     country[8];      /* observer ISO country, "" = none */
    int32_t  lat_e5;
    int32_t  lon_e5;
    uint16_t range_nm;        /* 1..250 base */
    uint16_t max_range_nm;    /* widening ceiling; 0 = 250 */
    uint16_t poll_s;          /* request; ESP may only lengthen */
    uint16_t min_interval_s;  /* pacing floor; 0 = 30 */
    uint16_t daily_budget;    /* 0 = 500 */
    int16_t  alt_min_ft;      /* 0 = no floor */
    int16_t  alt_max_ft;      /* 0 = no ceiling */
    uint8_t  key_len;         /* 0..64 (v1 capped at 40 and truncated a
                                 50-char feeder key: "invalid api key") */
    uint8_t  key[64];         /* x-api-key, NOT NUL-terminated */
    uint8_t  watch_cs[9];     /* preferred callsign, NUL-padded */
    uint8_t  wifi_ssid_len;   /* 0..32 */
    uint8_t  wifi_ssid[32];
    uint8_t  wifi_pass_len;   /* 0..64 */
    uint8_t  wifi_pass[64];
} tl_cfg;

/* CFG_ACK (0x90), 8 bytes */
typedef struct __attribute__((packed)) {
    uint32_t applied_crc;
    uint8_t  flags;           /* bit0 adjusted */
    uint8_t  reserved[3];
} tl_cfg_ack;

/* ---- TRACK_DATA (0xA0), 184 bytes ---- */
/* flags */
#define TL_F_ON_GROUND    (1u << 0)
#define TL_F_EMERGENCY    (1u << 1)
#define TL_F_ROUTE_KNOWN  (1u << 2)
#define TL_F_ROUTE_PLAUSIBLE (1u << 3)
#define TL_F_HAS_TYPE     (1u << 4)
#define TL_F_HAS_REG      (1u << 5)
#define TL_F_FROM_CACHE   (1u << 6)
#define TL_F_HAS_CARRIER  (1u << 7)

/* carrier_src */
#define TL_CSRC_NONE     0u
#define TL_CSRC_ADSBDB   1u
#define TL_CSRC_STANDING 2u

/* sentinels */
#define TL_ALT_UNKNOWN   0x7FFFFFFF
#define TL_GS_UNKNOWN    0xFFFFu
#define TL_ETA_UNKNOWN   0xFFFFu
#define TL_PROGRESS_UNKNOWN 0xFFu

typedef struct __attribute__((packed)) {
    uint8_t  state;
    uint8_t  flags;
    uint16_t seq;             /* increments only when the target changes */
    uint32_t hex;
    char     callsign[9];
    char     reg[9];
    char     type[5];         /* ICAO type designator */
    char     orig_icao[5];
    char     orig_iata[4];
    char     dest_icao[5];
    char     dest_iata[4];
    char     orig_name[20];
    char     dest_name[20];
    int32_t  alt_ft;
    uint16_t gs_kt;
    uint16_t track_deg10;
    uint16_t dist_nm10;
    uint16_t brg_deg;
    uint8_t  progress_pct;
    uint16_t remain_nm10;
    uint16_t eta_min;
    int32_t  lat_e5;
    int32_t  lon_e5;
    uint16_t age_s;
    uint16_t fetch_age_s;
    uint16_t poll_next_s;
    uint16_t quota_rem;
    uint8_t  http_code;
    int8_t   rssi;
    char     carrier_icao[4];
    char     carrier_iata[3];
    char     carrier_name[24];
    uint8_t  carrier_src;
    uint8_t  reserved[4];
    uint16_t query_range_nm10;  /* the radius the ESP actually queried
                                   (post-widening), x10; 0 = unknown —
                                   readers of the 160-byte revision
                                   ignore this (length-tolerant) */
    uint8_t  reserved2[2];      /* keeps the record 4-aligned */
} tl_track_data;

/* ---- LOG_GET (0x30) request, 4 bytes ---- */
typedef struct __attribute__((packed)) {
    uint16_t since_seq;
    uint8_t  level_min;
    uint8_t  max_records;
} tl_log_req;

/* ---- LOG_DATA (0xB0) ---- */
#define TL_LOG_TAG_MAX 24u
#define TL_LOG_MSG_MAX 160u
#define TL_LOG_LEVELS  5u    /* 0 E, 1 W, 2 I, 3 D, 4 V */

typedef struct __attribute__((packed)) {
    uint16_t next_seq;
    uint16_t dropped_total;
    uint8_t  count;
    uint8_t  flags;           /* bit0: more pending */
    uint16_t reserved;
} tl_log_hdr;                 /* 8 bytes */

typedef struct __attribute__((packed)) {
    uint16_t seq;
    uint32_t ts_ms;
    uint8_t  level;
    uint8_t  tag_len;
    uint8_t  msg_len;
    char     tag[TL_LOG_TAG_MAX];
    char     msg[TL_LOG_MSG_MAX];
} tl_log_rec;                 /* 193 bytes */

/* ---- encode/decode (shared, host-testable) ----
 * Frame layout: hdr(8) | payload(len) | crc32(4) | zero pad to TL_FRAME_SIZE.
 * tl_frame_encode returns TL_FRAME_SIZE on success, -1 on bad args.
 * tl_frame_decode returns 0 on success (*out filled, *payload_len set),
 * or the status code it failed with (ERR_FRAMING / ERR_CRC). */
int tl_frame_encode(uint8_t *buf, size_t size, uint8_t type, uint8_t status,
                    uint16_t seq, const void *payload, uint16_t len);
int tl_frame_decode(const uint8_t *buf, size_t size, tl_hdr *out,
                    const uint8_t **payload, uint16_t *payload_len);

static inline uint16_t tl_le16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t tl_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void tl_put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)(v >> 8);
}
static inline void tl_put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);       p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}

#ifdef __cplusplus
}
#endif

/* ---- size contract (compile-time, every side) ---- */
#ifdef __cplusplus
static_assert(sizeof(tl_hdr) == 8, "tl_hdr");
static_assert(sizeof(tl_hello_resp) == 64, "tl_hello_resp");
static_assert(sizeof(tl_status_req) == 24, "tl_status_req");
static_assert(sizeof(tl_status_resp) == 60, "tl_status_resp");
static_assert(sizeof(tl_cfg) == 204, "tl_cfg");
static_assert(sizeof(tl_cfg_ack) == 8, "tl_cfg_ack");
static_assert(sizeof(tl_track_data) == 164, "tl_track_data");
static_assert(sizeof(tl_log_req) == 4, "tl_log_req");
static_assert(sizeof(tl_log_hdr) == 8, "tl_log_hdr");
static_assert(sizeof(tl_log_rec) == 193, "tl_log_rec");
#endif
