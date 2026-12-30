#include "image.h"

#include <stdlib.h>
#include <string.h>

#include "inflate.h"

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

bool wd_png_size(const uint8_t *png, size_t len, int *width, int *height)
{
    if (len < 33 || memcmp(png, "\x89PNG\r\n\x1a\n", 8) || memcmp(png + 12, "IHDR", 4)) return false;
    uint32_t w = be32(png + 16), h = be32(png + 20);
    if (!w || !h || w > 4096 || h > 4096) return false;
    *width = (int)w;
    *height = (int)h;
    return true;
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static bool unfilter(uint8_t *raw, size_t stride, int height, size_t bpp)
{
    const uint8_t *up = NULL;
    for (int y = 0; y < height; y++) {
        uint8_t *row = raw + (stride + 1) * (size_t)y + 1;
        int type = row[-1];
        if (type > 4) return false;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= bpp ? row[i - bpp] : 0, b = up ? up[i] : 0;
            int c = up && i >= bpp ? up[i - bpp] : 0;
            row[i] = (uint8_t)(row[i] + (type == 1 ? a : type == 2 ? b
                             : type == 3 ? (a + b) / 2 : type == 4 ? paeth(a, b, c) : 0));
        }
        up = row;
    }
    return true;
}

bool wd_png_decode(const uint8_t *png, size_t len, uint16_t *pixels)
{
    static const uint8_t channels[7] = {1, 0, 3, 1, 2, 0, 4};
    int width, height;
    if (!wd_png_size(png, len, &width, &height)) return false;
    int depth = png[24], type = png[25];
    if (type > 6 || !channels[type] || png[26] || png[27] || png[28]) return false;
    if (depth != 8 && depth != 16 && !((type == 0 || type == 3) && (depth == 1 || depth == 2 || depth == 4)))
        return false;

    uint8_t palette[256][4];
    uint32_t key = 0xffffffffu;
    memset(palette, 0, sizeof palette);
    for (int i = 0; i < 256; i++) palette[i][3] = 255;
    uint8_t *idat = malloc(len);
    size_t idat_len = 0;
    if (!idat) return false;
    for (size_t pos = 8; pos + 12 <= len;) {
        uint32_t n = be32(png + pos);
        const uint8_t *name = png + pos + 4, *body = png + pos + 8;
        if (n > len - pos - 12) break;
        if (!memcmp(name, "PLTE", 4)) {
            for (uint32_t i = 0; i < n / 3 && i < 256; i++) memcpy(palette[i], body + i * 3, 3);
        } else if (!memcmp(name, "tRNS", 4)) {
            if (type == 3) for (uint32_t i = 0; i < n && i < 256; i++) palette[i][3] = body[i];
            else if (type == 0 && n >= 2) key = body[1];
            else if (type == 2 && n >= 6) key = (uint32_t)body[1] << 16 | (uint32_t)body[3] << 8 | body[5];
        } else if (!memcmp(name, "IDAT", 4)) {
            memcpy(idat + idat_len, body, n);
            idat_len += n;
        } else if (!memcmp(name, "IEND", 4)) {
            break;
        }
        pos += n + 12;
    }

    size_t bits = (size_t)channels[type] * (size_t)depth, stride = ((size_t)width * bits + 7) / 8;
    size_t bpp = bits < 8 ? 1 : bits / 8, step = depth == 16 ? 2 : 1, size = (stride + 1) * (size_t)height;
    uint8_t *raw = malloc(size);
    bool ok = raw && wd_zlib(idat, idat_len, raw, size) && unfilter(raw, stride, height, bpp);
    for (int y = 0; ok && y < height; y++) {
        const uint8_t *row = raw + (stride + 1) * (size_t)y + 1;
        for (int x = 0; x < width; x++) {
            uint32_t r, g, b, a = 255;
            if (type == 3 || type == 0) {
                uint32_t v = depth >= 8 ? row[(size_t)x * step]
                    : (uint32_t)row[x * depth / 8] >> (8 - depth - x * depth % 8) & ((1u << depth) - 1);
                if (type == 3) {
                    r = palette[v][0]; g = palette[v][1]; b = palette[v][2]; a = palette[v][3];
                } else {
                    if (v == key) a = 0;
                    r = g = b = depth < 8 ? v * 255 / ((1u << depth) - 1) : v;
                }
            } else {
                const uint8_t *p = row + (size_t)x * bpp;
                r = p[0];
                if (type == 4) { g = b = r; a = p[step]; }
                else {
                    g = p[step]; b = p[2 * step];
                    if (type == 6) a = p[3 * step];
                    else if ((r << 16 | g << 8 | b) == key) a = 0;
                }
            }
            *pixels++ = a ? wd_rgb565(r, g, b) : WD_TRANSPARENT;
        }
    }
    free(raw);
    free(idat);
    return ok;
}
