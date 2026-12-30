#include "heap.h"

#include <stdlib.h>
#include <string.h>

bool heap_init(heap *h, uint32_t base, uint32_t size)
{
    *h = (heap){.capacity = 256, .count = 1, .size = size};
    h->blocks = malloc((size_t)h->capacity * sizeof *h->blocks);
    if (!h->blocks) return false;
    h->blocks[0] = (heap_block){base, size, false};
    return true;
}

void heap_free_all(heap *h)
{
    free(h->blocks);
    memset(h, 0, sizeof *h);
}

static int find(const heap *h, uint32_t addr)
{
    int lo = 0, hi = h->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (h->blocks[mid].addr == addr) return h->blocks[mid].used ? mid : -1;
        if (h->blocks[mid].addr < addr) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

uint32_t heap_alloc(heap *h, uint32_t size)
{
    if (size > h->size) return 0;
    size = size ? (size + 15) & ~15u : 16;
    for (int i = 0; i < h->count; i++) {
        heap_block *b = &h->blocks[i];
        if (b->used || b->size < size) continue;
        if (b->size > size) {
            if (h->count == h->capacity) {
                heap_block *more = realloc(h->blocks, (size_t)h->capacity * 2 * sizeof *more);
                if (!more) return 0;
                h->blocks = more;
                h->capacity *= 2;
                b = &h->blocks[i];
            }
            memmove(b + 2, b + 1, (size_t)(h->count - i - 1) * sizeof *b);
            b[1] = (heap_block){b->addr + size, b->size - size, false};
            h->count++;
        }
        b->size = size;
        b->used = true;
        h->used += size;
        if (h->used > h->peak) h->peak = h->used;
        return b->addr;
    }
    return 0;
}

bool heap_release(heap *h, uint32_t addr)
{
    int i = find(h, addr);
    if (i < 0) return false;
    h->blocks[i].used = false;
    h->used -= h->blocks[i].size;
    int first = i > 0 && !h->blocks[i - 1].used ? i - 1 : i;
    int last = i + 1 < h->count && !h->blocks[i + 1].used ? i + 1 : i;
    if (first < last) {
        for (int j = first + 1; j <= last; j++) h->blocks[first].size += h->blocks[j].size;
        memmove(&h->blocks[first + 1], &h->blocks[last + 1], (size_t)(h->count - last - 1) * sizeof(heap_block));
        h->count -= last - first;
    }
    return true;
}

uint32_t heap_block_size(const heap *h, uint32_t addr)
{
    int i = find(h, addr);
    return i < 0 ? 0 : h->blocks[i].size;
}
