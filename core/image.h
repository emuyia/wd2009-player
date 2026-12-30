#ifndef WD_IMAGE_H
#define WD_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// the game skips this value when drawing
#define WD_TRANSPARENT 0xfff7

static inline uint16_t wd_rgb565(uint32_t r, uint32_t g, uint32_t b)
{
    return (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | (b & 0xff) >> 3);
}

bool wd_png_size(const uint8_t *png, size_t len, int *width, int *height);
bool wd_png_decode(const uint8_t *png, size_t len, uint16_t *pixels);

#endif
