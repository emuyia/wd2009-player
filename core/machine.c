#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arm.h"
#include "heap.h"
#include "image.h"
#include "inflate.h"
#include "point.h"
#include "program.h"
#include "smaf.h"
#include "wd.h"

#define RAM_BASE 0x10000000u
#define RAM_SIZE 0x01000000u
#define IMPORT_ROOT 0x10001000u
#define IMPORT_TABLES 0x10002000u
#define IMPORT_STUBS 0x10010000u
#define RETURN_STUB 0x10000800u
// text at 0x10100000, data at 0x10200000
#define STACK_TOP 0x10700000u
#define STACK_SIZE 0x00080000u
#define SCREEN_HANDLE 0x10700100u
#define SCREEN_PIXELS 0x10710000u   // the game reads just outside it
#define HEAP_BASE 0x10800000u
#define HEAP_SIZE (RAM_BASE + RAM_SIZE - HEAP_BASE)

#define PACKAGES 16
#define SLOTS 64
#define SVC_CALL 0xc0
#define SVC_RETURN 0xc1
#define SVC_CENTRE 0xc2

// measured from footage of a Samsung SPH-W8400
#define NS_PER_INSTRUCTION 11
#define NS_PER_PIXEL_COPIED 150
#define NS_PER_PIXEL_DECODED 300
#define NS_PER_PIXEL_SHOWN 380
#define NS_PER_BYTE_LOADED 1000
#define NS_PER_FILE_WRITE 150000000

#define M_ERROR 0xffffffffu
#define M_INVALID 0xfffffff7u        // -9
#define M_NOENT 0xfffffff4u          // -12
#define M_NOMEM 0xffffffeeu          // -18
#define M_BADFORMAT 0xffffffe7u      // -25
#define M_IMAGE_DONE 1u
#define M_ISCONN 0xfffffff6u         // -10
#define M_TIMEDOUT 0xffffffccu       // -52

#define MAX_TIMERS 32
#define MAX_FILES 32
#define MAX_OPEN 16
#define MAX_CLIPS 16
#define MAX_KEYS 32

typedef struct { uint32_t addr; uint64_t due; } timer;
typedef struct { char name[128]; uint8_t *data; uint32_t size; bool dirty; } file;
typedef struct { int file; uint32_t pos; bool open, readable, writable; } open_file;
typedef struct {
    uint32_t handle;
    uint8_t *data;
    uint32_t size, capacity;
    int volume;
    bool playing, repeat;
    smaf_player *player;
} clip;

struct wd_machine {
    arm_cpu cpu;
    uint8_t *ram;
    heap heap;
    wd_program program;
    wd_host host;
    wd_config config;
    wd_state state;
    char error[256];

    uint64_t now;        // ns
    uint64_t target;
    uint64_t slice_start;
    bool busy;

    timer timers[MAX_TIMERS];
    struct { uint32_t function, a, b; } reply;
    struct { uint8_t key; bool down; } keys[MAX_KEYS];
    int key_head, key_count;
    bool held[WD_KEY_COUNT];
    pointer pointer;

    file files[MAX_FILES];
    int file_count;
    open_file open[MAX_OPEN];
    clip clips[MAX_CLIPS];
    uint32_t strtok_next;

    uint16_t screen[WD_WIDTH * WD_HEIGHT];
    uint32_t screen_serial;
    uint64_t calls, frames;
    uint8_t reported[PACKAGES][SLOTS];
    float *mix;
    int mix_size;
};

static void logf_(wd_machine *m, wd_log_level level, const char *fmt, ...)
{
    char text[1024];
    va_list ap;
    if (!m->host.log) return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    m->host.log(m->host.user, level, text);
}

static void crash(wd_machine *m, const char *fmt, ...)
{
    va_list ap;
    if (m->state != WD_RUNNING) return;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof m->error, fmt, ap);
    va_end(ap);
    m->state = WD_CRASHED;
    m->cpu.stop = true;
    logf_(m, WD_LOG_ERROR, "%s", m->error);
}

static uint32_t rd32(wd_machine *m, uint32_t a) { return arm_r32(&m->cpu, a); }
static void wr32(wd_machine *m, uint32_t a, uint32_t v) { arm_w32(&m->cpu, a, v); }

uint8_t *wd_memory(wd_machine *m, uint32_t addr, uint32_t size)
{
    uint32_t o = addr - RAM_BASE;
    return o < RAM_SIZE && size <= RAM_SIZE - o ? m->ram + o : NULL;
}

static uint32_t clamp_range(uint32_t addr, uint32_t size)
{
    uint32_t o = addr - RAM_BASE;
    if (o >= RAM_SIZE) return 0;
    return size < RAM_SIZE - o ? size : RAM_SIZE - o;
}

static const char *str(wd_machine *m, uint32_t addr)
{
    uint8_t *p = wd_memory(m, addr, 1);
    return p ? (const char *)p : "";
}

static void put_str(wd_machine *m, uint32_t addr, const char *s, uint32_t len)
{
    uint8_t *p = wd_memory(m, addr, len + 1);
    if (!p) return;
    memcpy(p, s, len);
    p[len] = 0;
}

static uint32_t arg(wd_machine *m, int i)
{
    return i < 4 ? m->cpu.r[i] : rd32(m, m->cpu.r[13] + (uint32_t)(i - 4) * 4);
}

static uint64_t scaled(const wd_machine *m, uint64_t ns)
{
    return m->config.handset_speed > 0 ? ns * 100 / (uint64_t)m->config.handset_speed : 0;
}

static void spend(wd_machine *m, uint64_t ns) { m->now += scaled(m, ns); }

static uint64_t clock_now(const wd_machine *m)
{
    if (!m->busy) return m->now;
    return m->now + scaled(m, (m->cpu.icount - m->slice_start) * NS_PER_INSTRUCTION);
}

static uint32_t format(wd_machine *m, char *out, uint32_t size, const char *f, int next)
{
    uint32_t n = 0;
#define PUT(c) do { if (n + 1 < size) out[n] = (char)(c); n++; } while (0)
    for (; *f; f++) {
        if (*f != '%') { PUT(*f); continue; }
        char spec[32] = "%", text[400];
        int len = 1, wide = 0;
        const char *start = f++;
        while (*f && strchr("-+ #0123456789.*", *f) && len < 20) {
            if (*f == '*') len += snprintf(spec + len, 12, "%d", (int)arg(m, next++));
            else spec[len++] = *f;
            f++;
        }
        while (*f == 'l' || *f == 'h') wide += *f++ == 'l';
        uint64_t v = 0;
        if (*f && strchr("diuxXoc", *f)) {
            v = arg(m, next++);
            if (wide >= 2) v |= (uint64_t)arg(m, next++) << 32;
            else if (*f == 'd' || *f == 'i') v = (uint64_t)(int64_t)(int32_t)v;
        }
        switch (*f) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o':
            spec[len++] = 'l'; spec[len++] = 'l'; spec[len++] = *f; spec[len] = 0;
            snprintf(text, sizeof text, spec, (long long)v);
            for (const char *s = text; *s; s++) PUT(*s);
            break;
        case 'c': PUT(v); break;
        case 's': case 'p': {
            uint32_t p = arg(m, next++);
            spec[len++] = *f == 's' ? 's' : 'x'; spec[len] = 0;
            if (*f == 'p') { snprintf(text, sizeof text, "%08x", (unsigned)p); }
            else if (len == 2) { for (const char *s = str(m, p); *s; s++) PUT(*s); break; }
            else snprintf(text, sizeof text, spec, str(m, p));
            for (const char *s = text; *s; s++) PUT(*s);
            break;
        }
        case '%': PUT('%'); break;
        case 0: f--;
            // fall through
        default:
            for (const char *s = start; s <= f; s++) PUT(*s);
        }
    }
#undef PUT
    if (size) out[n < size ? n : size - 1] = 0;
    return n < size ? n : size ? size - 1 : 0;
}

static uint32_t guest_strtok(wd_machine *m, uint32_t s, const char *delims)
{
    if (!s) s = m->strtok_next;
    uint8_t *p = wd_memory(m, s, 1);
    if (!s || !p) return 0;
    char *start = (char *)p + strspn((char *)p, delims);
    if (!*start) { m->strtok_next = 0; return 0; }
    char *end = start + strcspn(start, delims);
    m->strtok_next = *end ? (uint32_t)((uint8_t *)end - m->ram) + RAM_BASE + 1 : 0;
    *end = 0;
    return (uint32_t)((uint8_t *)start - m->ram) + RAM_BASE;
}

// an id is the address of a cell holding the block's address
static uint32_t alloc_id(wd_machine *m, uint32_t size, bool zero)
{
    if (size > HEAP_SIZE) return 0;
    uint32_t id = heap_alloc(&m->heap, size + 16);
    if (!id) {
        logf_(m, WD_LOG_ERROR, "out of memory: %u bytes asked for, %u in use", size, m->heap.used);
        return 0;
    }
    if (zero) memset(wd_memory(m, id, size + 16), 0, size + 16);
    wr32(m, id, id + 8);
    return id;
}

static void cancel_timer(wd_machine *m, uint32_t addr)
{
    for (int i = 0; i < MAX_TIMERS; i++)
        if (m->timers[i].addr == addr) m->timers[i].addr = 0;
}

static void free_id(wd_machine *m, uint32_t id)
{
    uint32_t size = heap_block_size(&m->heap, id);
    if (!size) return;
    for (int i = 0; i < MAX_TIMERS; i++)
        if (m->timers[i].addr - id < size) m->timers[i].addr = 0;
    heap_release(&m->heap, id);
}

// +0 descriptor, +4 pixels, +8 width, height, stride, bits per pixel, address of +4
#define FB_SIZE 32

typedef struct { int w, h; uint16_t *px; } surface;

static void write_fb(wd_machine *m, uint32_t handle, uint32_t pixels, uint32_t w, uint32_t h)
{
    uint32_t v[7] = {handle + 8, pixels, w, h, w * 2, 16, handle + 4};
    for (int i = 0; i < 7; i++) wr32(m, handle + (uint32_t)i * 4, v[i]);
}

// the game reads slightly past the edges
static uint32_t new_fb(wd_machine *m, uint32_t w, uint32_t h, uint32_t margin, uint16_t fill)
{
    if (!w || !h || w > 4096 || h > 4096) return 0;
    uint32_t total = w * h + margin * 2, handle = heap_alloc(&m->heap, FB_SIZE + total * 2);
    if (!handle) return 0;
    uint16_t *p = (uint16_t *)wd_memory(m, handle + FB_SIZE, total * 2);
    for (uint32_t i = 0; i < total; i++) p[i] = fill;
    write_fb(m, handle, handle + FB_SIZE + margin * 2, w, h);
    return handle;
}

static bool get_surface(wd_machine *m, uint32_t handle, surface *s)
{
    if (!handle) handle = SCREEN_HANDLE;
    uint32_t w = rd32(m, handle + 8), h = rd32(m, handle + 12), px = rd32(m, handle + 4);
    if (rd32(m, handle) != handle + 8 || !w || !h || w > 4096 || h > 4096 || px & 1) return false;
    *s = (surface){(int)w, (int)h, (uint16_t *)wd_memory(m, px, w * h * 2)};
    return s->px != NULL;
}

enum { GC_CLIP = 0, GC_CLIPPED = 16, GC_FG = 20, GC_BG = 24, GC_ALPHA = 28, GC_OP = 32,
       GC_OP_ARG = 36, GC_FONT = 40, GC_STYLE = 44, GC_XOR = 48, GC_OFFSET = 52, GC_SIZE = 60 };

static void init_context(wd_machine *m, uint32_t gc)
{
    uint8_t *p = wd_memory(m, gc, GC_SIZE);
    if (!p) return;
    memset(p, 0, GC_SIZE);
    wr32(m, gc + 8, 0x7fffffff);
    wr32(m, gc + 12, 0x7fffffff);
    wr32(m, gc + GC_BG, 0xffff);
    wr32(m, gc + GC_ALPHA, 255);
}

static void set_context(wd_machine *m, uint32_t gc, uint32_t field, uint32_t v)
{
    static const uint8_t at[] = {0, GC_FG, GC_BG, GC_ALPHA, GC_OP, GC_OP_ARG, GC_FONT, GC_STYLE, GC_XOR};
    if (field == 0) { // left, top, right, bottom
        for (uint32_t i = 0; v && i < 4; i++) wr32(m, gc + i * 4, rd32(m, v + i * 4));
        wr32(m, gc + GC_CLIPPED, v != 0);
    } else if (field < sizeof at) {
        wr32(m, gc + at[field], v);
    } else if (field == 9) {
        wr32(m, gc + GC_OFFSET, rd32(m, v));
        wr32(m, gc + GC_OFFSET + 4, rd32(m, v + 4));
    }
}

static bool clip_rect(wd_machine *m, uint32_t gc, const surface *to, int *x, int *y, int *w, int *h,
                      int *cut_x, int *cut_y)
{
    int64_t l = 0, t = 0, r = to->w, b = to->h, x0 = *x, y0 = *y, x1, y1;
    if (gc) {
        x0 += (int32_t)rd32(m, gc + GC_OFFSET);
        y0 += (int32_t)rd32(m, gc + GC_OFFSET + 4);
        if (rd32(m, gc + GC_CLIPPED)) {
            int64_t c[4];
            for (uint32_t i = 0; i < 4; i++) c[i] = (int32_t)rd32(m, gc + i * 4);
            if (c[0] > l) l = c[0];
            if (c[1] > t) t = c[1];
            if (c[2] < r) r = c[2];
            if (c[3] < b) b = c[3];
        }
    }
    x1 = x0 + *w;
    y1 = y0 + *h;
    int64_t left = x0 > l ? x0 : l, top = y0 > t ? y0 : t;
    if (x1 > r) x1 = r;
    if (y1 > b) y1 = b;
    if (left >= x1 || top >= y1) return false;
    *cut_x = (int)(left - x0);
    *cut_y = (int)(top - y0);
    *x = (int)left; *y = (int)top; *w = (int)(x1 - left); *h = (int)(y1 - top);
    return true;
}

static void fill_rect(wd_machine *m)
{
    surface s;
    int x = (int)arg(m, 1), y = (int)arg(m, 2), w = (int)arg(m, 3), h = (int)arg(m, 4), cx, cy;
    uint32_t gc = arg(m, 5);
    if (!get_surface(m, arg(m, 0), &s) || !clip_rect(m, gc, &s, &x, &y, &w, &h, &cx, &cy)) return;
    uint16_t colour = gc ? (uint16_t)rd32(m, gc + GC_FG) : 0;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) s.px[(y + j) * s.w + x + i] = colour;
    spend(m, (uint64_t)w * (uint64_t)h * NS_PER_PIXEL_COPIED);
}

static void copy_fb(wd_machine *m)
{
    surface d, s;
    int x = (int)arg(m, 1), y = (int)arg(m, 2), w = (int)arg(m, 3), h = (int)arg(m, 4), cx, cy;
    int sx = (int)arg(m, 6), sy = (int)arg(m, 7);
    if (!get_surface(m, arg(m, 0), &d) || !get_surface(m, arg(m, 5), &s)) return;
    if (sx < 0) { w += sx; x -= sx; sx = 0; }
    if (sy < 0) { h += sy; y -= sy; sy = 0; }
    if (w > s.w - sx) w = s.w - sx;
    if (h > s.h - sy) h = s.h - sy;
    if (w <= 0 || h <= 0 || !clip_rect(m, arg(m, 8), &d, &x, &y, &w, &h, &cx, &cy)) return;
    sx += cx;
    sy += cy;
    bool backwards = d.px == s.px && y > sy;
    for (int i = 0; i < h; i++) {
        int j = backwards ? h - 1 - i : i;
        memmove(d.px + (y + j) * d.w + x, s.px + (sy + j) * s.w + sx, (size_t)w * 2);
    }
    spend(m, (uint64_t)w * (uint64_t)h * NS_PER_PIXEL_COPIED);
}

static void flush_lcd(wd_machine *m)
{
    surface s;
    if (!get_surface(m, arg(m, 1), &s)) return;
    int x = (int)arg(m, 2), y = (int)arg(m, 3), w = (int)arg(m, 4), h = (int)arg(m, 5);
    int cx, cy;
    surface lcd = {s.w < WD_WIDTH ? s.w : WD_WIDTH, s.h < WD_HEIGHT ? s.h : WD_HEIGHT, m->screen};
    if (!clip_rect(m, 0, &lcd, &x, &y, &w, &h, &cx, &cy)) return;
    for (int i = y; i < y + h; i++) memcpy(m->screen + i * WD_WIDTH + x, s.px + i * s.w + x, (size_t)w * 2);
    m->screen_serial++;
    m->frames++;
    spend(m, (uint64_t)w * (uint64_t)h * NS_PER_PIXEL_SHOWN);
}

static uint32_t create_image(wd_machine *m, uint32_t out, uint32_t id, uint32_t off, uint32_t len)
{
    wr32(m, out, 0);
    uint32_t size = heap_block_size(&m->heap, id);
    if (!size || len > size || off > size - len) return M_INVALID;
    const uint8_t *png = wd_memory(m, rd32(m, id) + off, len);
    int w, h;
    if (!png || !wd_png_size(png, len, &w, &h)) return M_BADFORMAT;
    uint32_t fb = new_fb(m, (uint32_t)w, (uint32_t)h, (uint32_t)w + 8, WD_TRANSPARENT);
    uint32_t image = fb ? heap_alloc(&m->heap, 16) : 0;
    if (!image) {
        logf_(m, WD_LOG_ERROR, "out of memory for a %dx%d image", w, h);
        free_id(m, fb);
        return M_NOMEM;
    }
    if (!wd_png_decode(png, len, (uint16_t *)wd_memory(m, rd32(m, fb + 4), (uint32_t)(w * h * 2)))) {
        free_id(m, fb);
        free_id(m, image);
        return M_BADFORMAT;
    }
    wr32(m, image, fb);
    wr32(m, out, image);
    // the game never frees this
    if (off == 0) free_id(m, id);
    spend(m, (uint64_t)w * (uint64_t)h * NS_PER_PIXEL_DECODED);
    return M_IMAGE_DONE;
}

static uint32_t image_fb(wd_machine *m, uint32_t image)
{
    return heap_block_size(&m->heap, image) ? rd32(m, image) : 0;
}

static uint32_t image_property(wd_machine *m, uint32_t image, uint32_t what)
{
    uint32_t fb = image_fb(m, image);
    if (!fb) return 0;
    return what == 4 ? rd32(m, fb + 8) : what == 5 ? rd32(m, fb + 12) : what == 6 ? 16 : 0;
}

static uint32_t display_info(wd_machine *m, uint32_t out)
{
    static const uint32_t info[] = {16, 16, WD_WIDTH, WD_HEIGHT, WD_WIDTH * 2, 1, 0xf800, 0x001f, 0x07e0};
    for (uint32_t i = 0; i < 9; i++) wr32(m, out + i * 4, info[i]);
    return 0;
}

static int find_file(wd_machine *m, const char *name, bool create)
{
    if (*name == '/') name++;
    for (int i = 0; i < m->file_count; i++)
        if (!strcmp(m->files[i].name, name)) return i;
    if (m->file_count == MAX_FILES || !*name || strlen(name) >= sizeof m->files[0].name ||
        strstr(name, "..") || strpbrk(name, "/\\:"))
        return -1;
    file f = {.size = 0};
    size_t size = 0;
    strcpy(f.name, name);
    const wd_file *shipped = wd_program_file(&m->program, name);
    if (m->host.load) f.data = m->host.load(m->host.user, name, &size);
    if (!f.data && shipped && (f.data = malloc(shipped->size + 1)) != NULL) {
        memcpy(f.data, shipped->data, shipped->size);
        size = shipped->size;
    }
    if (!f.data && !create) return -1;
    f.size = (uint32_t)size;
    m->files[m->file_count] = f;
    return m->file_count++;
}

static uint32_t fs_open(wd_machine *m, const char *name, uint32_t flags)
{
    // 1 read, 2 append, 4 truncate, 8 read and write
    bool writes = (flags & 14) != 0;
    int f = find_file(m, name, writes), fd = 0;
    if (f < 0) return M_NOENT;
    while (fd < MAX_OPEN && m->open[fd].open) fd++;
    if (fd == MAX_OPEN) return M_ERROR;
    if (flags & 4) { m->files[f].size = 0; m->files[f].dirty = true; }
    m->open[fd] = (open_file){f, flags & 2 ? m->files[f].size : 0, true, !writes || flags & 8, writes};
    return (uint32_t)fd + 1;
}

static open_file *get_open(wd_machine *m, uint32_t fd)
{
    return fd - 1 < MAX_OPEN && m->open[fd - 1].open ? &m->open[fd - 1] : NULL;
}

static uint32_t fs_read(wd_machine *m, uint32_t fd, uint32_t to, uint32_t len)
{
    open_file *o = get_open(m, fd);
    if (!o || !o->readable || (int32_t)len < 0) return M_ERROR;
    file *f = &m->files[o->file];
    uint32_t left = o->pos < f->size ? f->size - o->pos : 0;
    if (len > left) len = left;
    len = clamp_range(to, len);
    if (len) memcpy(wd_memory(m, to, len), f->data + o->pos, len);
    o->pos += len;
    spend(m, (uint64_t)len * NS_PER_BYTE_LOADED);
    return len;
}

static uint32_t fs_write(wd_machine *m, uint32_t fd, uint32_t from, uint32_t len)
{
    open_file *o = get_open(m, fd);
    if (!o || !o->writable || len > 1u << 20 || clamp_range(from, len) != len) return M_ERROR;
    file *f = &m->files[o->file];
    uint32_t end = o->pos + len;
    if (end > 4u << 20) return M_ERROR;
    if (end > f->size) {
        uint8_t *more = realloc(f->data, end);
        if (!more) return M_ERROR;
        f->data = more;
        f->size = end;
    }
    if (len) memcpy(f->data + o->pos, wd_memory(m, from, len), len);
    o->pos = end;
    f->dirty = true;
    return len;
}

static uint32_t fs_close(wd_machine *m, uint32_t fd)
{
    open_file *o = get_open(m, fd);
    if (!o) return M_ERROR;
    file *f = &m->files[o->file];
    o->open = false;
    if (o->writable && f->dirty) {
        f->dirty = false;
        spend(m, NS_PER_FILE_WRITE);
        if (m->host.save && !m->host.save(m->host.user, f->name, f->data, f->size))
            logf_(m, WD_LOG_ERROR, "could not save %s", f->name);
    }
    return 0;
}

static uint32_t fs_attribute(wd_machine *m, const char *name, uint32_t out)
{
    int f = find_file(m, name, false);
    if (f < 0) return M_ERROR;
    wr32(m, out, 0);
    wr32(m, out + 4, (uint32_t)(m->config.clock_ms / 1000));
    wr32(m, out + 8, m->files[f].size);
    return 0;
}

static clip *get_clip(wd_machine *m, uint32_t handle)
{
    for (int i = 0; handle && i < MAX_CLIPS; i++)
        if (m->clips[i].handle == handle) return &m->clips[i];
    return NULL;
}

static void stop_clip(clip *c)
{
    smaf_close(c->player);
    c->player = NULL;
    c->playing = false;
}

static uint32_t clip_create(wd_machine *m, uint32_t capacity)
{
    clip *c = NULL;
    for (int i = 0; !c && i < MAX_CLIPS; i++)
        if (!m->clips[i].handle) c = &m->clips[i];
    uint32_t handle = c ? heap_alloc(&m->heap, 64) : 0;
    if (!handle) return 0;
    *c = (clip){.handle = handle, .capacity = capacity, .volume = 100};
    return handle;
}

static uint32_t clip_free(wd_machine *m, uint32_t handle)
{
    clip *c = get_clip(m, handle);
    if (!c) return M_ERROR;
    stop_clip(c);
    free(c->data);
    heap_release(&m->heap, handle);
    memset(c, 0, sizeof *c);
    return 0;
}

static uint32_t clip_put(wd_machine *m, uint32_t handle, uint32_t from, uint32_t len)
{
    clip *c = get_clip(m, handle);
    if (!c || len > c->capacity - c->size || clamp_range(from, len) != len) return M_ERROR;
    uint8_t *more = realloc(c->data, c->size + len + 1);
    if (!more) return M_ERROR;
    c->data = more;
    memcpy(more + c->size, wd_memory(m, from, len), len);
    c->size += len;
    return len;
}

static uint32_t clip_play(wd_machine *m, uint32_t handle, bool repeat)
{
    clip *c = get_clip(m, handle);
    if (!c) return M_ERROR;
    stop_clip(c);
    c->player = smaf_open(c->data, c->size, m->config.sample_rate);
    if (!c->player) {
        logf_(m, WD_LOG_ERROR, "a sound of %u bytes could not be played", c->size);
        return M_ERROR;
    }
    c->playing = true;
    c->repeat = repeat;
    return 0;
}

// the loudest sound peaks at a quarter of full scale
#define OUTPUT_GAIN 2.8f

void wd_audio(wd_machine *m, int16_t *out, int frames)
{
    if (frames > m->mix_size) {
        float *more = realloc(m->mix, (size_t)frames * 2 * sizeof *more);
        if (!more) { memset(out, 0, (size_t)frames * 4); return; }
        m->mix = more;
        m->mix_size = frames;
    }
    memset(m->mix, 0, (size_t)frames * 2 * sizeof *m->mix);
    for (int i = 0; i < MAX_CLIPS; i++) {
        clip *c = &m->clips[i];
        if (c->playing && !smaf_render(c->player, m->mix, frames, (float)c->volume / 100, c->repeat))
            stop_clip(c);
    }
    for (int i = 0; i < frames * 2; i++) {
        float v = m->mix[i] * OUTPUT_GAIN * 32767;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

static uint32_t set_timer(wd_machine *m, uint32_t addr, uint64_t ms, uint32_t param)
{
    timer *t = NULL;
    if (!addr || !rd32(m, addr) || ms >> 40) return M_INVALID;
    for (int i = 0; i < MAX_TIMERS; i++) {
        if (m->timers[i].addr == addr) return 0xfffffffbu; // already running
        if (!t && !m->timers[i].addr) t = &m->timers[i];
    }
    if (!t) return M_NOMEM;
    uint64_t now = clock_now(m), due_ms = now / 1000000 + ms;
    *t = (timer){addr, now + ms * 1000000};
    wr32(m, addr + 4, param);
    wr32(m, addr + 8, (uint32_t)ms);
    wr32(m, addr + 12, (uint32_t)(ms >> 32));
    wr32(m, addr + 16, (uint32_t)due_ms);
    wr32(m, addr + 20, (uint32_t)(due_ms >> 32));
    wr32(m, addr + 24, 1);
    return 0;
}

static uint32_t system_property(wd_machine *m, const char *name, uint32_t out, uint32_t size)
{
    const char *phone = m->config.phone_number[0] ? m->config.phone_number : "01000000000";
    const char *v = !strcmp(name, "PHONENUMBER") || !strcmp(name, "MIN") ? phone
                  : !strcmp(name, "PHONEMODEL") ? "SCH-W600"
                  : !strcmp(name, "ROAMING_AREA") ? "0" : "";
    logf_(m, WD_LOG_INFO, "system property \"%s\" is \"%s\"", name, v);
    uint32_t len = (uint32_t)strlen(v);
    if (!size) return 0;
    if (len >= size) len = size - 1;
    put_str(m, out, v, len);
    return len;
}

static uint32_t parse_ip(const char *s)
{
    unsigned a, b, c, d;
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || (a | b | c | d) > 255) return M_ERROR;
    return a << 24 | b << 16 | c << 8 | d;
}

enum { KNL = 0, GRP = 1, FS = 3, MISC = 4, NET = 5, UTIL = 6, MDA = 7, CLIB = 14 };
#define CALL(package, offset) ((package) << 8 | (offset))

static bool dispatch(wd_machine *m, uint32_t package, uint32_t offset)
{
    uint32_t *r = m->cpu.r, a = r[0], b = r[1], c = r[2], d = r[3], ret = 0;

    switch (CALL(package, offset)) {
    case CALL(KNL, 0x00): { // MC_knlPrintk
        char text[512];
        ret = format(m, text, sizeof text, str(m, a), 1);
        if (m->host.log) m->host.log(m->host.user, WD_LOG_GAME, text);
        break;
    }
    case CALL(KNL, 0x04): { // MC_knlSprintk
        char text[2048];
        ret = format(m, text, sizeof text, str(m, b), 2);
        put_str(m, a, text, ret);
        break;
    }
    case CALL(KNL, 0x1c): // MC_knlExit
        logf_(m, WD_LOG_INFO, "the game exited with code %d", (int)a);
        m->state = WD_EXITED;
        m->cpu.stop = true;
        break;
    case CALL(KNL, 0x50): ret = alloc_id(m, a, false); break; // MC_knlAlloc
    case CALL(KNL, 0x54): ret = alloc_id(m, a, true); break;  // MC_knlCalloc
    case CALL(KNL, 0x58): free_id(m, a); break;               // MC_knlFree
    case CALL(KNL, 0x5c): ret = HEAP_SIZE; break;             // MC_knlGetTotalMemory
    case CALL(KNL, 0x60): ret = HEAP_SIZE - m->heap.used; break; // MC_knlGetFreeMemory
    case CALL(KNL, 0x64): // MC_knlDefTimer
        cancel_timer(m, a);
        for (uint32_t i = 4; i < 28; i += 4) wr32(m, a + i, 0);
        wr32(m, a, b);
        break;
    case CALL(KNL, 0x68): // MC_knlSetTimer, ms is unaligned
        ret = set_timer(m, a, b | (uint64_t)c << 32, d);
        break;
    case CALL(KNL, 0x6c): cancel_timer(m, a); wr32(m, a + 24, 0); break; // MC_knlUnsetTimer
    case CALL(KNL, 0x70): { // MC_knlCurrentTime
        uint64_t ms = (uint64_t)m->config.clock_ms + clock_now(m) / 1000000;
        ret = (uint32_t)ms;
        r[1] = (uint32_t)(ms >> 32);
        break;
    }
    case CALL(KNL, 0x74): ret = system_property(m, str(m, a), b, c); break; // MC_knlGetSystemProperty
    case CALL(KNL, 0x7c): { // MC_knlGetResourceID
        const char *name = str(m, a);
        uint32_t i = 0;
        while (i < m->program.resource_count && strcmp(m->program.resources[i].name, name)) i++;
        bool found = i < m->program.resource_count;
        if (!found) logf_(m, WD_LOG_INFO, "no resource called \"%s\"", name);
        wr32(m, b, found ? m->program.resources[i].size : 0);
        ret = found ? i : M_NOENT;
        break;
    }
    case CALL(KNL, 0x80): { // MC_knlGetResource
        if (a >= m->program.resource_count) { ret = M_NOENT; break; }
        const wd_resource *res = &m->program.resources[a];
        uint8_t *to = wd_memory(m, rd32(m, b), res->size);
        if (!to || c < res->size) { ret = M_INVALID; break; }
        memcpy(to, res->data, res->size);
        spend(m, (uint64_t)res->size * NS_PER_BYTE_LOADED);
        break;
    }
    case CALL(KNL, 0xc8): // opens the browser
        logf_(m, WD_LOG_INFO, "the game wants to open a web page: %s %s %s", str(m, a), str(m, c), str(m, d));
        break;

    case CALL(GRP, 0x00): ret = image_property(m, a, b); break; // MC_grpGetImageProperty
    case CALL(GRP, 0x04): ret = image_fb(m, a); break;          // MC_grpGetImageFrameBuffer
    case CALL(GRP, 0x08): ret = SCREEN_HANDLE; break;           // MC_grpGetScreenFrameBuffer
    case CALL(GRP, 0x0c): free_id(m, a); break;                 // MC_grpDestroyOffScreenFrameBuffer
    case CALL(GRP, 0x10): ret = new_fb(m, a, b, 4096, 0); break; // MC_grpCreateOffScreenFrameBuffer
    case CALL(GRP, 0x14): init_context(m, a); break;            // MC_grpInitContext
    case CALL(GRP, 0x18): set_context(m, a, b, c); break;       // MC_grpSetContext
    case CALL(GRP, 0x2c): fill_rect(m); break;                  // MC_grpFillRect
    case CALL(GRP, 0x30): copy_fb(m); break; // MC_grpCopyFrameBuffer
    case CALL(GRP, 0x54): flush_lcd(m); break;                  // MC_grpFlushLcd
    case CALL(GRP, 0x58): ret = wd_rgb565(a, b, c); break;      // MC_grpGetPixelFromRGB
    case CALL(GRP, 0x5c): { // MC_grpGetRGBFromPixel
        uint32_t red = a >> 11 & 31, green = a >> 5 & 63, blue = a & 31;
        if (b) wr32(m, b, red << 3 | red >> 2);
        if (c) wr32(m, c, green << 2 | green >> 4);
        if (d) wr32(m, d, blue << 3 | blue >> 2);
        break;
    }
    case CALL(GRP, 0x60): ret = display_info(m, b); break;      // MC_grpGetDisplayInfo
    case CALL(GRP, 0x80): ret = create_image(m, a, b, c, d); break; // MC_grpCreateImage
    case CALL(GRP, 0x84): // MC_grpDestroyImage
        free_id(m, image_fb(m, a));
        free_id(m, a);
        break;
    case CALL(GRP, 0xd0): wr32(m, b, SCREEN_HANDLE); break;     // returns the screen

    case CALL(FS, 0x00): ret = fs_open(m, str(m, a), b); break;  // MC_fsOpen
    case CALL(FS, 0x04): ret = fs_read(m, a, b, c); break;       // MC_fsRead
    case CALL(FS, 0x08): ret = fs_write(m, a, b, c); break;      // MC_fsWrite
    case CALL(FS, 0x0c): ret = fs_close(m, a); break;            // MC_fsClose
    case CALL(FS, 0x14): ret = fs_attribute(m, str(m, a), b); break; // MC_fsFileAttribute
    case CALL(FS, 0x3c): ret = find_file(m, str(m, a), false) < 0 ? M_NOENT : 0; break; // MC_fsIsExist

    case CALL(MISC, 0x00): break; // MC_miscBackLight

    // the servers are gone, so every connection times out
    case CALL(NET, 0x00): // MC_netConnect
        logf_(m, WD_LOG_INFO, "the game tried to go online");
        ret = M_ISCONN;
        break;
    case CALL(NET, 0x04): m->reply.function = 0; break; // MC_netClose
    case CALL(NET, 0x08): ret = 1; break;               // MC_netSocket
    case CALL(NET, 0x0c): // MC_netSocketConnect
        m->reply.function = d, m->reply.a = a, m->reply.b = M_TIMEDOUT;
        break;
    case CALL(NET, 0x18): break; // MC_netSocketClose
    case CALL(NET, 0x2c): // MC_netGetHostAddr
        m->reply.function = c, m->reply.a = 0x7f000001, m->reply.b = d;
        break;
    case CALL(NET, 0x10): case CALL(NET, 0x14): case CALL(NET, 0x34): case CALL(NET, 0x38):
        ret = M_ERROR;
        break;
    case CALL(UTIL, 0x04): ret = (a >> 8 & 255) | (a & 255) << 8; break; // MC_utilHtons
    case CALL(UTIL, 0x10): ret = parse_ip(str(m, a)); break;     // MC_utilInetAddrInt
    case CALL(UTIL, 0x14): { // MC_utilInetAddrStr
        char text[20];
        int n = snprintf(text, sizeof text, "%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255);
        put_str(m, b, text, (uint32_t)n);
        break;
    }

    case CALL(MDA, 0x00): ret = clip_create(m, b); break;        // MC_mdaClipCreate
    case CALL(MDA, 0x04): ret = clip_free(m, a); break;          // MC_mdaClipFree
    case CALL(MDA, 0x10): ret = clip_put(m, a, b, c); break;     // MC_mdaClipPutData
    case CALL(MDA, 0x34): { // MC_mdaClipSetVolume
        clip *k = get_clip(m, a);
        if (k) k->volume = (int)b < 0 ? 0 : b > 100 ? 100 : (int)b;
        break;
    }
    case CALL(MDA, 0x38): ret = clip_play(m, a, b != 0); break;  // MC_mdaPlay
    case CALL(MDA, 0x44): { // MC_mdaStop
        clip *k = get_clip(m, a);
        if (k) stop_clip(k);
        else ret = M_ERROR;
        break;
    }
    case CALL(MDA, 0x54): // MC_mdaVibrator
        if (m->host.vibrate) m->host.vibrate(m->host.user, (int)a, (int)b);
        break;
    case CALL(MDA, 0x60): break; // unknown, called once at the start

    case CALL(CLIB, 0x00): { // strcpy
        const char *s = str(m, b);
        uint32_t n = (uint32_t)strlen(s);
        uint8_t *to = wd_memory(m, a, n + 1);
        if (to) memmove(to, s, n + 1);
        ret = a;
        break;
    }
    case CALL(CLIB, 0x10): ret = (uint32_t)strcmp(str(m, a), str(m, b)); break;
    case CALL(CLIB, 0x30): ret = (uint32_t)strlen(str(m, a)); break;
    case CALL(CLIB, 0x34): ret = guest_strtok(m, a, str(m, b)); break;
    case CALL(CLIB, 0x38): { // memcpy
        uint32_t n = clamp_range(a, clamp_range(b, c));
        if (n) memmove(wd_memory(m, a, n), wd_memory(m, b, n), n);
        ret = a;
        break;
    }
    case CALL(CLIB, 0x48): { // memset
        uint32_t n = clamp_range(a, c);
        if (n) memset(wd_memory(m, a, n), (int)(b & 255), n);
        ret = a;
        break;
    }
    case CALL(CLIB, 0x50): ret = (uint32_t)strtol(str(m, a), NULL, 10); break;
    default:
        return false;
    }
    r[0] = ret;
    return true;
}

static void on_svc(void *user, arm_cpu *cpu, uint32_t number)
{
    wd_machine *m = user;
    if (number == SVC_RETURN) {
        cpu->stop = true;
        m->now = clock_now(m);
        m->slice_start = cpu->icount;
        m->busy = false;
        return;
    }
    if (number == SVC_CENTRE) {
        point_centre(m, &m->pointer);
        cpu->r[15] = cpu->r[14] & ~1u;
        return;
    }
    uint32_t index = (cpu->r[15] - 2 - IMPORT_STUBS) / 4, package = index / SLOTS, slot = index % SLOTS;
    if (number != SVC_CALL || index >= PACKAGES * SLOTS) {
        crash(m, "The game ran a system call that does not exist (%#x).", (unsigned)number);
        return;
    }
    uint32_t args[4], from = cpu->r[14] & ~1u;
    memcpy(args, cpu->r, sizeof args);
    m->calls++;
    bool known = dispatch(m, package, slot * 4);
    if (!known) {
        if (!m->reported[package][slot]) {
            m->reported[package][slot] = 1;
            logf_(m, WD_LOG_ERROR, "platform call %u:%02x is not implemented (%x, %x, %x, %x from %x)", package,
                  slot * 4, args[0], args[1], args[2], args[3], from - WD_TEXT_BASE);
        }
        cpu->r[0] = 0;
    }
    if (m->config.log_calls)
        logf_(m, WD_LOG_CALLS, "%llu %u:%02x %x %x %x %x -> %x (%x)", (unsigned long long)(clock_now(m) / 1000),
              package, slot * 4, args[0], args[1], args[2], args[3], cpu->r[0], from - WD_TEXT_BASE);
}

static void begin(wd_machine *m, uint32_t function, uint32_t a, uint32_t b, uint32_t c)
{
    arm_cpu *cpu = &m->cpu;
    memset(cpu->r, 0, sizeof cpu->r);
    cpu->r[0] = a;
    cpu->r[1] = b;
    cpu->r[2] = c;
    cpu->r[13] = STACK_TOP;
    cpu->r[14] = RETURN_STUB | 1;
    cpu->thumb = function & 1;
    cpu->r[15] = function & ~1u;
    m->slice_start = cpu->icount;
    m->busy = true;
}

static void begin_key(wd_machine *m)
{
    static const int16_t codes[WD_KEY_COUNT] = {
        [WD_KEY_UP] = -1, [WD_KEY_DOWN] = -2, [WD_KEY_LEFT] = -3, [WD_KEY_RIGHT] = -4, [WD_KEY_OK] = -5,
        [WD_KEY_SOFT1] = -6, [WD_KEY_SOFT2] = -7, [WD_KEY_SEND] = -10, [WD_KEY_END] = -11,
        [WD_KEY_CLEAR] = -16, [WD_KEY_0] = '0', '1', '2', '3', '4', '5', '6', '7', '8', '9',
        [WD_KEY_STAR] = '*', [WD_KEY_POUND] = '#',
    };
    int i = m->key_head;
    m->key_head = (m->key_head + 1) % MAX_KEYS;
    m->key_count--;
    begin(m, m->program.entry[WD_ENTRY_EVENT], m->keys[i].down ? 2 : 3, (uint32_t)(int32_t)codes[m->keys[i].key], 0);
}

static timer *next_timer(wd_machine *m)
{
    timer *t = NULL;
    for (int i = 0; i < MAX_TIMERS; i++)
        if (m->timers[i].addr && (!t || m->timers[i].due < t->due)) t = &m->timers[i];
    return t;
}

// not another version of the game
static bool is_known(const wd_machine *m) { return m->program.data_size == 38248 && m->program.bss_size == 459628; }

#define RUNAWAY 4000000000ull

static void run_slice(wd_machine *m)
{
    uint64_t limit = 20000000;
    if (m->config.handset_speed > 0) {
        uint64_t left = (m->target - m->now) * (uint64_t)m->config.handset_speed / 100 / NS_PER_INSTRUCTION;
        limit = left < 1 ? 1 : left < limit ? left : limit;
    }
    m->slice_start = m->cpu.icount;
    arm_run(&m->cpu, limit);
    m->now += scaled(m, (m->cpu.icount - m->slice_start) * NS_PER_INSTRUCTION);
    m->slice_start = m->cpu.icount;
    if (m->cpu.fault && m->state == WD_RUNNING)
        crash(m, "The game crashed (at %#x, instruction %#x).", (unsigned)(m->cpu.fault_pc - WD_TEXT_BASE),
              (unsigned)m->cpu.fault_op);
}

wd_state wd_run(wd_machine *m, uint64_t nanoseconds)
{
    m->target += nanoseconds;
    uint64_t began = m->cpu.icount;
    while (m->state == WD_RUNNING && (m->now < m->target || (m->busy && !m->config.handset_speed))) {
        if (m->busy) {
            run_slice(m);
            if (m->cpu.icount - began > RUNAWAY) crash(m, "The game stopped responding.");
            continue;
        }
        if (is_known(m)) point_update(m, &m->pointer);
        if (m->key_count) {
            begin_key(m);
        } else if (m->reply.function) {
            uint32_t function = m->reply.function;
            m->reply.function = 0;
            begin(m, function, m->reply.a, m->reply.b, 0);
        } else {
            timer *t = next_timer(m);
            if (!t || t->due > m->target) { m->now = m->target; break; }
            if (t->due > m->now) m->now = t->due;
            uint32_t addr = t->addr;
            t->addr = 0;
            wr32(m, addr + 24, 0);
            if (is_known(m)) point_frame(m, &m->pointer);
            begin(m, rd32(m, addr), addr, rd32(m, addr + 4), 0);
        }
    }
    return m->state;
}

void wd_press(wd_machine *m, wd_key key, bool down)
{
    if (key >= WD_KEY_COUNT || m->held[key] == down || m->key_count == MAX_KEYS) return;
    m->held[key] = down;
    int i = (m->key_head + m->key_count++) % MAX_KEYS;
    m->keys[i].key = (uint8_t)key;
    m->keys[i].down = down;
}

void wd_point(wd_machine *m, int x, int y, bool down)
{
    if (is_known(m)) point_move(&m->pointer, x, y, down);
    else wd_press(m, WD_KEY_OK, down);
}

void wd_point_away(wd_machine *m) { m->pointer.on = m->pointer.down = false; }

bool wd_has_hand(const wd_machine *m) { return is_known(m) && point_has_hand((wd_machine *)m); }

void wd_set_speed(wd_machine *m, int handset_speed) { m->config.handset_speed = handset_speed; }

#define GAME(address) rd32(m, GAME_DATA(address))
#define GAME_PART GAME(0x010780d8)
#define GAME_PLACE GAME(0x010780c0)
#define GAME_MODE GAME(0x0100a6fc)
#define GAME_ITEMS 0x0100ac00
#define GAME_HAS_TORCH GAME(0x0100e9b8)
#define GAME_HAS_MAP (GAME(0x0100e9bc) || GAME(0x0100e9c0))
#define GAME_SERVER_STEP GAME(0x01078524)
#define ITEM_MEMO_PAD 0x3c

#define BIT(key) (1u << (key))
#define ARROWS (BIT(WD_KEY_UP) | BIT(WD_KEY_DOWN) | BIT(WD_KEY_LEFT) | BIT(WD_KEY_RIGHT))
#define DIGITS (0x3ffu << WD_KEY_0)

static uint32_t playing_keys(wd_machine *m)
{
    uint32_t keys = ARROWS | BIT(WD_KEY_OK) | BIT(WD_KEY_CLEAR) | BIT(WD_KEY_STAR) | BIT(WD_KEY_7) | BIT(WD_KEY_9);
    if (GAME_HAS_MAP) keys |= BIT(WD_KEY_POUND);
    for (int i = 0; i < 20; i++)
        if (GAME(GAME_ITEMS + i * 4) == ITEM_MEMO_PAD) keys |= BIT(WD_KEY_SEND);
    return keys;
}

static wd_view view_of(wd_machine *m, uint32_t *keys)
{
    const uint32_t menu = ARROWS | BIT(WD_KEY_OK) | BIT(WD_KEY_CLEAR);
    uint32_t part = GAME_PART, place = GAME_PLACE;
    bool puzzle = GAME_MODE == 8;
    *keys = menu;
    if (part == 0x47 || (part == 0x46 && GAME_SERVER_STEP == 6)) { // answer 1 or 2
        *keys = BIT(WD_KEY_1) | BIT(WD_KEY_2);
        return WD_VIEW_NUMBERS;
    }
    if (part != 0x3c) return WD_VIEW_MENU;
    switch (place) {
    case 0x0f: case 0x10: case 0x1e: case 0x2f: case 0x30: case 0x3e: case 0x4e: case 0x4f: case 0x5d:
        *keys = playing_keys(m) | BIT(WD_KEY_0);
        return WD_VIEW_CORRIDOR;
    case 0x46:
        *keys = ARROWS | BIT(WD_KEY_CLEAR) | BIT(WD_KEY_1) | BIT(WD_KEY_3) | BIT(WD_KEY_STAR) | BIT(WD_KEY_POUND);
        return WD_VIEW_MAP;
    case 0x1b: case 0x52: // these have a cursor too
        if (!puzzle) break;
        *keys = menu | DIGITS;
        return WD_VIEW_NUMBERS;
    case 0x47:
        if (!puzzle) break;
        *keys = DIGITS | BIT(WD_KEY_OK) | BIT(WD_KEY_CLEAR);
        return WD_VIEW_NUMBERS;
    case 0x4d:
        if (!puzzle) break;
        *keys = BIT(WD_KEY_UP) | BIT(WD_KEY_DOWN) | BIT(WD_KEY_OK) | BIT(WD_KEY_0);
        return WD_VIEW_GEMS;
    case 0x1f4: // items, diary, phone, settings
        *keys = menu | BIT(WD_KEY_1) | BIT(WD_KEY_3);
        return WD_VIEW_MENU;
    case 0x57: case 0x60: case 0x61: case 0x62: return WD_VIEW_MENU;
    default:
        if (place >= 0x64) return WD_VIEW_MENU; // scenes and mini-games
    }
    *keys = playing_keys(m);
    if (GAME(GAME_ITEMS)) *keys |= BIT(WD_KEY_1) | BIT(WD_KEY_3);
    if (GAME_HAS_TORCH) *keys |= BIT(WD_KEY_0);
    if (place == 0x52) *keys &= ~(BIT(WD_KEY_1) | BIT(WD_KEY_3) | BIT(WD_KEY_POUND) | BIT(WD_KEY_SEND));
    return WD_VIEW_ROOM;
}

wd_view wd_current_view(const wd_machine *m, uint32_t *keys)
{
    if (!is_known(m)) {
        *keys = ~0u;
        return WD_VIEW_ROOM;
    }
    return view_of((wd_machine *)m, keys);
}

static void build_imports(wd_machine *m)
{
    for (uint32_t p = 0; p < PACKAGES; p++) {
        wr32(m, IMPORT_ROOT + p * 4, IMPORT_TABLES + p * SLOTS * 4);
        for (uint32_t s = 0; s < SLOTS; s++) {
            uint32_t i = p * SLOTS + s, stub = IMPORT_STUBS + i * 4;
            arm_w16(&m->cpu, stub, 0xdf00 | SVC_CALL);
            arm_w16(&m->cpu, stub + 2, 0x4770); // bx lr
            wr32(m, IMPORT_TABLES + i * 4, stub | 1);
        }
    }
    arm_w16(&m->cpu, RETURN_STUB, 0xdf00 | SVC_RETURN);
    wr32(m, m->program.import_slot, IMPORT_ROOT);
}

// memory before the game starts
static uint8_t *fresh_ram(wd_machine *m)
{
    const wd_program *p = &m->program;
    uint8_t *ram = calloc(1, RAM_SIZE), *old = m->ram;
    if (!ram) return NULL;
    m->ram = m->cpu.ram = ram;
    memcpy(wd_memory(m, WD_TEXT_BASE, p->text_size), p->text, p->text_size);
    memcpy(wd_memory(m, WD_DATA_BASE, p->data_size), p->data, p->data_size);
    if (is_known(m) && arm_r16(&m->cpu, CENTRE_END) == 0x4770) arm_w16(&m->cpu, CENTRE_END, 0xdf00 | SVC_CENTRE);
    build_imports(m);
    write_fb(m, SCREEN_HANDLE, SCREEN_PIXELS, WD_WIDTH, WD_HEIGHT);
    m->ram = m->cpu.ram = old;
    return ram;
}

wd_machine *wd_open(const uint8_t *dump, size_t len, const wd_config *config, const wd_host *host, char *err,
                    size_t err_len)
{
    wd_machine *m = calloc(1, sizeof *m);
    if (!m) { snprintf(err, err_len, "Out of memory."); return NULL; }
    if (host) m->host = *host;
    if (config) m->config = *config;
    if (m->config.sample_rate <= 0) m->config.sample_rate = 44100;
    wd_program *p = &m->program;
    if (!wd_program_load(p, dump, len, err, err_len)) { wd_close(m); return NULL; }
    if ((uint64_t)WD_DATA_BASE + p->data_size + p->bss_size > STACK_TOP - STACK_SIZE) {
        snprintf(err, err_len, "This program is too big.");
        wd_close(m);
        return NULL;
    }
    m->cpu.svc = on_svc;
    m->cpu.user = m;
    arm_reset(&m->cpu, NULL, RAM_BASE, RAM_SIZE);
    m->ram = m->cpu.ram = fresh_ram(m);
    if (!m->ram || !heap_init(&m->heap, HEAP_BASE, HEAP_SIZE - 16)) {
        snprintf(err, err_len, "Out of memory.");
        wd_close(m);
        return NULL;
    }
    point_reset(m, &m->pointer);
    begin(m, p->entry[WD_ENTRY_START], 0, 0, 0);
    logf_(m, WD_LOG_INFO, "loaded the %s version: %u bytes of code, %u resources", p->carrier, p->text_size,
          p->resource_count);
    return m;
}

// then the screen and the rest of sync_state()
typedef struct { uint32_t magic, program, crc; } state_head;
#define STATE_MAGIC 0x31534457u // WDS1
#define PAGE 4096

typedef struct { uint8_t *data; size_t at, size; bool loading, bad; } state_io;

static void sync(state_io *s, void *field, size_t size)
{
    if (s->loading) {
        s->bad |= size > s->size - s->at;
        if (s->bad) return;
        memcpy(field, s->data + s->at, size);
    } else {
        if (size > s->size - s->at) {
            size_t bigger = (s->at + size) * 2;
            uint8_t *more = realloc(s->data, bigger);
            s->bad |= !more;
            if (s->bad) return;
            s->data = more;
            s->size = bigger;
        }
        memcpy(s->data + s->at, field, size);
    }
    s->at += size;
}
#define SYNC(field) sync(s, &(field), sizeof(field))

// only pages that changed
static void sync_ram(wd_machine *m, state_io *s)
{
    uint8_t *fresh = fresh_ram(m);
    uint32_t at = 0;
    s->bad |= !fresh;
    if (s->loading) m->ram = m->cpu.ram = fresh;
    while (!s->bad) {
        if (!s->loading) while (at < RAM_SIZE && !memcmp(m->ram + at, fresh + at, PAGE)) at += PAGE;
        SYNC(at);
        if (at >= RAM_SIZE) break;
        s->bad |= at % PAGE != 0;
        if (!s->bad) sync(s, m->ram + at, PAGE);
        at += PAGE;
    }
    if (!s->loading) free(fresh);
}

static void sync_heap(heap *h, state_io *s)
{
    uint32_t left = HEAP_SIZE - 16;
    int count = h->count;
    SYNC(count);
    if (s->loading) {
        s->bad |= !heap_init(h, HEAP_BASE, left) || count < 1 || (size_t)count > s->size;
        heap_block *more = s->bad ? NULL : realloc(h->blocks, (size_t)count * sizeof *more);
        s->bad |= !more;
        if (s->bad) return;
        h->blocks = more;
        h->count = h->capacity = count;
    }
    for (int i = 0; i < count; i++) {
        heap_block *b = &h->blocks[i];
        uint32_t size = s->loading ? 0 : b->size | b->used; // a multiple of 16
        SYNC(size);
        if (!s->loading) continue;
        *b = (heap_block){HEAP_BASE + h->size - left, size & ~15u, size & 1};
        s->bad |= !b->size || b->size > left;
        if (s->bad) return;
        left -= b->size;
        if (b->used) h->used += b->size;
    }
    s->bad |= s->loading && left;
    h->peak = h->used > h->peak ? h->used : h->peak;
}

static void sync_clip(wd_machine *m, clip *c, state_io *s)
{
    uint8_t playing = c->playing, repeat = c->repeat;
    uint64_t position = smaf_position(c->player);
    if (s->loading) *c = (clip){0};
    SYNC(c->handle);
    if (!c->handle) return;
    SYNC(c->volume);
    SYNC(c->capacity);
    SYNC(c->size);
    if (s->loading) {
        s->bad |= c->size > s->size - s->at || c->size > c->capacity;
        c->data = s->bad ? NULL : malloc((size_t)c->size + 1);
        s->bad |= !c->data;
    }
    if (!s->bad) sync(s, c->data, c->size);
    SYNC(playing);
    SYNC(repeat);
    SYNC(position);
    if (!s->loading || s->bad || !playing) return;
    c->player = smaf_open(c->data, c->size, m->config.sample_rate);
    if (!c->player) return;
    smaf_seek(c->player, position);
    c->playing = true;
    c->repeat = repeat;
}

static void sync_state(wd_machine *m, state_io *s)
{
    uint32_t held = 0;
    for (int i = 0; i < WD_KEY_COUNT; i++) held |= (uint32_t)m->held[i] << i;
    SYNC(m->screen);
    SYNC(m->now);
    SYNC(m->config.clock_ms);
    SYNC(m->strtok_next);
    SYNC(held);
    for (int i = 0; i < MAX_TIMERS; i++) {
        SYNC(m->timers[i].addr);
        SYNC(m->timers[i].due);
    }
    SYNC(m->reply.function);
    SYNC(m->reply.a);
    SYNC(m->reply.b);
    sync_heap(&m->heap, s);
    for (int i = 0; i < MAX_CLIPS; i++) sync_clip(m, &m->clips[i], s);
    sync_ram(m, s);
    if (s->loading) for (int i = 0; i < WD_KEY_COUNT; i++) m->held[i] = held >> i & 1;
}

static void free_memory(wd_machine *m)
{
    for (int i = 0; i < MAX_CLIPS; i++) {
        stop_clip(&m->clips[i]);
        free(m->clips[i].data);
    }
    heap_free_all(&m->heap);
    free(m->ram);
}

uint8_t *wd_save_state(wd_machine *m, size_t *size)
{
    // finish the current event, so no registers need keeping
    uint64_t began = m->cpu.icount;
    while (m->state == WD_RUNNING && (m->busy || m->key_count)) {
        if (!m->busy) begin_key(m);
        run_slice(m);
        if (m->cpu.icount - began > RUNAWAY) return NULL;
    }
    if (m->state != WD_RUNNING) return NULL;
    state_io s = {0};
    state_head head = {STATE_MAGIC, m->program.crc, 0};
    sync(&s, &head, sizeof head);
    sync_state(m, &s);
    if (s.bad) { free(s.data); return NULL; }
    head.crc = wd_crc32(0, s.data + sizeof head, s.at - sizeof head);
    memcpy(s.data, &head, sizeof head);
    *size = s.at;
    return s.data;
}

const uint8_t *wd_state_picture(const wd_machine *m, const uint8_t *data, size_t size)
{
    state_head head;
    if (size < WD_STATE_START) return NULL;
    memcpy(&head, data, sizeof head);
    return head.magic == STATE_MAGIC && head.program == m->program.crc ? data + sizeof head : NULL;
}

bool wd_load_state(wd_machine *m, const uint8_t *data, size_t size)
{
    state_head head;
    if (!wd_state_picture(m, data, size)) return false;
    memcpy(&head, data, sizeof head);
    if (wd_crc32(0, data + sizeof head, size - sizeof head) != head.crc) return false;
    wd_machine *next = malloc(sizeof *next);
    if (!next) return false;
    *next = *m;
    next->ram = NULL;
    next->heap = (heap){0};
    memset(next->clips, 0, sizeof next->clips);
    state_io s = {.data = (uint8_t *)data, .at = sizeof head, .size = size, .loading = true};
    sync_state(next, &s);
    if (!s.bad) {
        free_memory(m);
        *m = *next;
        m->state = WD_RUNNING;
        m->cpu.fault = false;
        memset(m->open, 0, sizeof m->open);
        m->target = m->now;
        m->key_count = 0;
        m->busy = false;
        m->screen_serial++;
        for (int i = 0; i < WD_KEY_COUNT; i++) wd_press(m, (wd_key)i, false);
        point_reset(m, &m->pointer);
    } else {
        free_memory(next);
    }
    free(next);
    return !s.bad;
}

void wd_close(wd_machine *m)
{
    if (!m) return;
    free_memory(m);
    for (int i = 0; i < m->file_count; i++) free(m->files[i].data);
    wd_program_free(&m->program);
    free(m->mix);
    free(m);
}

const char *wd_error(const wd_machine *m) { return m->error; }
const char *wd_carrier(const wd_machine *m) { return m->program.carrier; }

const uint8_t *wd_icon(const wd_machine *m, size_t *size)
{
    // some .wmr files hold several BMPs
    const uint8_t *best = NULL;
    *size = 0;
    for (size_t f = 0; f < m->program.file_count; f++) {
        const wd_file *w = &m->program.files[f];
        size_t n = strlen(w->name);
        if (n < 4 || strcmp(w->name + n - 4, ".wmr")) continue;
        for (size_t i = 0; i + 14 < w->size; i++) {
            const uint8_t *p = w->data + i;
            size_t len = p[2] | (size_t)p[3] << 8 | (size_t)p[4] << 16;
            if (p[0] != 'B' || p[1] != 'M' || p[5] || p[6] | p[7] | p[8] | p[9] || len > w->size - i) continue;
            if (len > *size) { best = p; *size = len; }
        }
    }
    return best;
}

uint64_t wd_time(const wd_machine *m) { return m->now; }

const uint16_t *wd_screen(const wd_machine *m, uint32_t *serial)
{
    if (serial) *serial = m->screen_serial;
    return m->screen;
}

void wd_get_stats(const wd_machine *m, wd_stats *out)
{
    *out = (wd_stats){m->cpu.icount, m->calls, m->frames, m->cpu.bad_reads, m->cpu.bad_writes,
                      m->heap.used, m->heap.peak, m->heap.size};
}
