#ifndef WD_INFLATE_H
#define WD_INFLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool wd_inflate(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len);
bool wd_zlib(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len);

uint32_t wd_crc32(uint32_t crc, const uint8_t *data, size_t len);

#endif
