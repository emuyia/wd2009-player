#ifndef WD_HEAP_H
#define WD_HEAP_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t addr, size;
    bool used;
} heap_block;

typedef struct {
    heap_block *blocks;
    int count, capacity;
    uint32_t size, used, peak;
} heap;

bool heap_init(heap *h, uint32_t base, uint32_t size);
void heap_free_all(heap *h);
uint32_t heap_alloc(heap *h, uint32_t size);  // 0 if full
bool heap_release(heap *h, uint32_t addr);
uint32_t heap_block_size(const heap *h, uint32_t addr);

#endif
