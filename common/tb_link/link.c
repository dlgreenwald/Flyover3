/* link.c — frame encode/decode, shared verbatim by both chips and the
 * host tests. No hardware dependencies. */
#include "link.h"
#include "crc32.h"

int tl_frame_encode(uint8_t *buf, size_t size, uint8_t type, uint8_t status,
                    uint16_t seq, const void *payload, uint16_t len) {
    if (!buf || size < TL_FRAME_SIZE || len > TL_MAX_PAYLOAD) return -1;
    if (len && !payload) return -1;
    memset(buf, 0, TL_FRAME_SIZE);
    buf[0] = 'T';
    buf[1] = 'L';
    buf[2] = type;
    buf[3] = status;
    tl_put_le16(buf + 4, seq);
    tl_put_le16(buf + 6, len);
    if (len) memcpy(buf + TL_HDR_SIZE, payload, len);
    tl_put_le32(buf + TL_HDR_SIZE + len, tl_crc32(buf, (size_t)TL_HDR_SIZE + len));
    return (int)TL_FRAME_SIZE;
}

int tl_frame_decode(const uint8_t *buf, size_t size, tl_hdr *out,
                    const uint8_t **payload, uint16_t *payload_len) {
    if (!buf || size < TL_FRAME_SIZE || !out || !payload || !payload_len)
        return TL_S_ERR_FRAMING;
    if (buf[0] != 'T' || buf[1] != 'L') return TL_S_ERR_FRAMING;
    uint16_t len = tl_le16(buf + 6);
    if (len > TL_MAX_PAYLOAD) return TL_S_ERR_FRAMING;
    uint32_t crc = tl_le32(buf + TL_HDR_SIZE + len);
    if (crc != tl_crc32(buf, (size_t)TL_HDR_SIZE + len)) return TL_S_ERR_CRC;
    out->magic[0] = buf[0];
    out->magic[1] = buf[1];
    out->type = buf[2];
    out->status = buf[3];
    out->seq = tl_le16(buf + 4);
    out->len = len;
    *payload = buf + TL_HDR_SIZE;
    *payload_len = len;
    return 0;
}
