#include "inflate.h"

#include <string.h>

typedef struct {
    const uint8_t *src;
    size_t len, pos;
    uint32_t bits;
    int nbits;
    bool bad;
} reader;

typedef struct {
    uint16_t count[16];
    uint16_t symbol[288];
} huffman;

static uint32_t take(reader *in, int n)
{
    while (in->nbits < n) {
        if (in->pos >= in->len) { in->bad = true; return 0; }
        in->bits |= (uint32_t)in->src[in->pos++] << in->nbits;
        in->nbits += 8;
    }
    uint32_t v = in->bits & ((1u << n) - 1);
    in->bits >>= n;
    in->nbits -= n;
    return v;
}

static bool build(huffman *h, const uint8_t *lengths, int n)
{
    uint16_t offset[16];
    int left = 1;
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    for (int i = 1; i < 16; i++) {
        left = left * 2 - h->count[i];
        if (left < 0) return false;
    }
    offset[1] = 0;
    for (int i = 1; i < 15; i++) offset[i + 1] = offset[i] + h->count[i];
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offset[lengths[i]]++] = (uint16_t)i;
    h->count[0] = 0;
    return true;
}

static int decode(reader *in, const huffman *h)
{
    int code = 0, first = 0, index = 0;
    for (int i = 1; i < 16; i++) {
        code |= (int)take(in, 1);
        if (in->bad) return -1;
        int count = h->count[i];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

bool wd_inflate(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len)
{
    static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
        2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97,
        129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5,
        6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    reader in = {src, src_len, 0, 0, 0, false};
    size_t out = 0;
    bool last;

    do {
        last = take(&in, 1);
        uint32_t type = take(&in, 2);
        if (in.bad || type == 3) return false;
        if (type == 0) {
            in.bits = 0;
            in.nbits = 0;
            if (in.pos + 4 > in.len) return false;
            size_t n = in.src[in.pos] | (size_t)in.src[in.pos + 1] << 8;
            in.pos += 4;
            if (n > in.len - in.pos || n > dst_len - out) return false;
            memcpy(dst + out, in.src + in.pos, n);
            in.pos += n;
            out += n;
            continue;
        }
        uint8_t lengths[320];
        huffman lit, dist;
        if (type == 1) {
            for (int i = 0; i < 288; i++) lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            build(&lit, lengths, 288);
            memset(lengths, 5, 30);
            build(&dist, lengths, 30);
        } else {
            int nlit = (int)take(&in, 5) + 257, ndist = (int)take(&in, 5) + 1;
            int ncode = (int)take(&in, 4) + 4, i = 0;
            if (nlit > 286 || ndist > 30) return false;
            memset(lengths, 0, sizeof lengths);
            for (; i < ncode; i++) lengths[order[i]] = (uint8_t)take(&in, 3);
            if (in.bad || !build(&lit, lengths, 19)) return false;
            for (i = 0; i < nlit + ndist;) {
                int sym = decode(&in, &lit), repeat;
                uint8_t value = 0;
                if (sym < 0) return false;
                if (sym < 16) { lengths[i++] = (uint8_t)sym; continue; }
                if (sym == 16) {
                    if (i == 0) return false;
                    value = lengths[i - 1];
                    repeat = 3 + (int)take(&in, 2);
                } else {
                    repeat = sym == 17 ? 3 + (int)take(&in, 3) : 11 + (int)take(&in, 7);
                }
                if (in.bad || i + repeat > nlit + ndist) return false;
                while (repeat--) lengths[i++] = value;
            }
            if (!build(&dist, lengths + nlit, ndist) || !build(&lit, lengths, nlit)) return false;
        }
        for (;;) {
            int sym = decode(&in, &lit);
            if (sym < 0) return false;
            if (sym < 256) {
                if (out >= dst_len) return false;
                dst[out++] = (uint8_t)sym;
                continue;
            }
            if (sym == 256) break;
            sym -= 257;
            if (sym >= 29) return false;
            size_t n = len_base[sym] + take(&in, len_extra[sym]);
            int d = decode(&in, &dist);
            if (d < 0 || d >= 30) return false;
            size_t back = dist_base[d] + take(&in, dist_extra[d]);
            if (in.bad || back > out || n > dst_len - out) return false;
            for (; n; n--, out++) dst[out] = dst[out - back];
        }
    } while (!last);
    return out == dst_len;
}

bool wd_zlib(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len)
{
    if (src_len < 6 || (src[0] & 15) != 8 || (src[0] << 8 | src[1]) % 31 || src[1] & 0x20)
        return false;
    return wd_inflate(src + 2, src_len - 2, dst, dst_len);
}

uint32_t wd_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
    crc = ~crc;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++) crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
