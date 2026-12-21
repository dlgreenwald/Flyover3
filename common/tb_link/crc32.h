/* crc32.h — CRC-32 (IEEE 802.3, zlib polynomial) shared by both chips. */
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Standard reflected CRC-32, init 0xFFFFFFFF, final xor 0xFFFFFFFF. */
uint32_t tl_crc32(const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
