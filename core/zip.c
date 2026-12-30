#include "zip.h"

#include <stdlib.h>
#include <string.h>

#include "inflate.h"

static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

bool wd_zip_list(const uint8_t *zip, size_t len,
                 bool (*fn)(void *user, const wd_zip_entry *entry), void *user)
{
    if (len < 22) return false;
    size_t end = len - 22, limit = end > 65535 ? end - 65535 : 0;
    while (u32(zip + end) != 0x06054b50) {
        if (end == limit) return false;
        end--;
    }
    size_t pos = u32(zip + end + 16);
    for (uint32_t n = u16(zip + end + 10); n; n--) {
        if (pos > len || len - pos < 46 || u32(zip + pos) != 0x02014b50) return false;
        const uint8_t *p = zip + pos;
        size_t name = u16(p + 28), next = 46 + name + u16(p + 30) + u16(p + 32);
        if (next > len - pos) return false;
        wd_zip_entry e = {
            .method = (uint16_t)u16(p + 10), .crc = u32(p + 16), .packed_size = u32(p + 20),
            .size = u32(p + 24), .offset = u32(p + 42),
        };
        if (name < sizeof e.name) {
            memcpy(e.name, p + 46, name);
            if (name && e.name[name - 1] != '/' && !fn(user, &e)) return true;
        }
        pos += next;
    }
    return true;
}

uint8_t *wd_zip_read(const uint8_t *zip, size_t len, const wd_zip_entry *e)
{
    if (e->offset > len || len - e->offset < 30 || u32(zip + e->offset) != 0x04034b50) return NULL;
    size_t start = (size_t)e->offset + 30 + u16(zip + e->offset + 26) + u16(zip + e->offset + 28);
    if (start > len || e->packed_size > len - start || e->size > 64u << 20) return NULL;
    uint8_t *out = malloc(e->size + 1u);
    if (!out) return NULL;
    bool ok = false;
    if (e->method == 0 && e->size == e->packed_size) {
        memcpy(out, zip + start, e->size);
        ok = true;
    } else if (e->method == 8) {
        ok = wd_inflate(zip + start, e->packed_size, out, e->size);
    }
    if (!ok || wd_crc32(0, out, e->size) != e->crc) {
        free(out);
        return NULL;
    }
    out[e->size] = 0;
    return out;
}
