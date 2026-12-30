//   0x00  u32 header size, ..., application id
//   0x20  image header
//           +00  "cyXN" (compressed) or "gwZH" (plain)
//           +08  header size
//           +1c  text size        +20  data size     +24  bss size
//           +28  relocation size  +30  resource pack size
//           +38  start, pause, resume, destroy, paint, event
//           +50  cyXN: stored sizes of text, data, bss, relocations, -, resources, -
//   then text, data, relocations, resources
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "inflate.h"
#include "program.h"

#define LINKED_DATA 0x01001000u

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> i * 8);
}

static bool relocate(uint8_t *seg, uint32_t size, const uint8_t *s, uint32_t len)
{
    const uint8_t *end = s + len;
    uint32_t at = 0;
    while (s < end) {
        uint32_t lead = *s++, kind = lead >> 4, dist = lead & 15;
        uint32_t extra = kind & 8 ? 3 : (kind & 3) == 2 ? 1 : (kind & 3) == 3 ? 2 : 0;
        if ((uint32_t)(end - s) < extra) return false;
        if (!(kind & 8) && (kind & 3) == 1) dist += 0x10;
        for (; extra; extra--) dist = dist << 8 | *s++;
        at += dist;
        if (kind & 8) continue; // already relative
        if (at > size || size - at < 4) return false;
        uint32_t v = rd32(seg + at);
        wr32(seg + at, kind & 4 ? v - LINKED_DATA + WD_DATA_BASE : v + WD_TEXT_BASE);
    }
    return true;
}

static bool load_resources(wd_program *p, const uint8_t *pack, uint32_t size)
{
    if (size < 0x1c) return false;
    p->pack = malloc(size + 1u);
    if (!p->pack) return false;
    memcpy(p->pack, pack, size);
    p->pack[size] = 0;
    uint32_t count = rd32(pack + 0x18), body = rd32(pack + 0x10) + 0x10;
    if (count > (size - 0x1c) / 8 || body > size) return false;
    p->resources = calloc(count ? count : 1, sizeof *p->resources);
    if (!p->resources) return false;
    uint32_t name = 0x1c + count * 8;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t off = rd32(pack + 0x1c + i * 8), len = rd32(pack + 0x20 + i * 8);
        if (name >= size || off > size - body || len > size - body - off) return false;
        p->resources[i] = (wd_resource){(char *)p->pack + name, p->pack + body + off, len};
        name += (uint32_t)strlen((char *)p->pack + name) + 1;
    }
    p->resource_count = count;
    return true;
}

static int damaged(char *err, size_t err_len, const char *what)
{
    snprintf(err, err_len, "The game's .daf file is damaged (%s).", what);
    return -1;
}

bool wd_is_daf(const uint8_t *data, size_t size)
{
    return size >= 0x8c && rd32(data) == 0x20 && (!memcmp(data + 0x20, "cyXN", 4) || !memcmp(data + 0x20, "gwZH", 4));
}

// v1.0.0 of the English patch has one bad byte
static void mend(uint8_t *daf, size_t size)
{
    const size_t at = 0x3f2f4;
    if (size == 2327028 && daf[at] == 0xc0 && wd_crc32(0, daf, size) == 0xe9b1605e) daf[at] = 0x5c;
}

// without a save the game asks its server
static bool add_blank_save(wd_program *p)
{
    static const char name[] = "DSPDATA";
    static const uint16_t values[][3] = { // from, to, value
        {0, 0, 1}, {1, 2, 5}, {3, 4, 1}, {6, 6, 1}, {14, 14, 100}, {19, 19, 1}, {80, 90, 2},
        {2861, 2861, 1}, {3140, 3140, 0x41}, {3160, 3160, 5},
    };
    const size_t size = 13676;
    wd_file *files = realloc(p->files, (p->file_count + 1) * sizeof *files);
    if (!files) return false;
    p->files = files;
    wd_file f = {malloc(sizeof name), calloc(1, size), size};
    files[p->file_count++] = f;
    if (!f.name || !f.data) return false;
    memcpy(f.name, name, sizeof name);
    for (size_t i = 0; i < sizeof values / sizeof *values; i++)
        for (uint32_t k = values[i][0]; k <= values[i][1]; k++) wr32(f.data + k * 4, values[i][2]);
    wr32(f.data + size - 4, 0x0147d082);
    return true;
}

int wd_load_skt(wd_program *p, char *err, size_t err_len)
{
    const wd_file *daf = NULL;
    for (size_t i = 0; i < p->file_count; i++) {
        size_t n = strlen(p->files[i].name);
        if (n > 4 && !memcmp(p->files[i].name + n - 4, ".daf", 4)) daf = &p->files[i];
    }
    if (!daf || !wd_is_daf(daf->data, daf->size)) return 0;
    mend(daf->data, daf->size);
    const uint8_t *head = daf->data + 0x20;
    bool packed = !memcmp(head, "cyXN", 4);

    uint32_t text = rd32(head + 0x1c), data = rd32(head + 0x20), bss = rd32(head + 0x24);
    uint32_t rel = rd32(head + 0x28), res = rd32(head + 0x30), start = 0x20 + rd32(head + 8);
    uint32_t stored = packed ? rd32(head + 0x50) : text;
    if (text < 4 || text > WD_DATA_BASE - WD_TEXT_BASE || data < 4 || data > 0x100000 || bss > 0x800000)
        return damaged(err, err_len, "sizes");
    if ((uint64_t)start + stored + data + rel + res > daf->size)
        return damaged(err, err_len, "it is cut short");

    p->text = calloc(1, text);
    p->data = calloc(1, data);
    if (!p->text || !p->data) return damaged(err, err_len, "out of memory");
    const uint8_t *s = daf->data + start;
    if (!packed) memcpy(p->text, s, text);
    else if (!wd_zlib(s, stored, p->text, text)) return damaged(err, err_len, "compressed code");
    s += stored;
    memcpy(p->data, s, data);
    s += data;
    if (rel >= 8) {
        uint32_t in_text = rd32(s), in_data = rd32(s + 4);
        if ((uint64_t)in_text + in_data > rel - 8 || !relocate(p->text, text, s + 8, in_text) ||
            !relocate(p->data, data, s + 8 + in_text, in_data))
            return damaged(err, err_len, "relocations");
    }
    s += rel;
    if (!load_resources(p, s, res)) return damaged(err, err_len, "resources");
    if (!wd_program_file(p, "DSPDATA") && !add_blank_save(p)) return damaged(err, err_len, "out of memory");

    p->carrier = "SKT";
    p->text_size = text;
    p->data_size = data;
    p->bss_size = bss;
    p->crc = wd_crc32(wd_crc32(0, p->text, text), p->data, data);
    p->import_slot = WD_DATA_BASE;
    for (int i = 0; i < WD_ENTRY_COUNT; i++) p->entry[i] = WD_TEXT_BASE + rd32(head + 0x38 + i * 4);
    return 1;
}
