// the game reads out of bounds, so stray accesses are counted and return 0
#ifndef WD_ARM_H
#define WD_ARM_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct arm_cpu arm_cpu;

typedef void (*arm_svc_fn)(void *user, arm_cpu *cpu, uint32_t number);

struct arm_cpu {
    uint32_t r[16];
    uint32_t nres, zres; // N is bit 31 of nres, Z is zres == 0
    uint32_t c, v, q;
    bool thumb;
    bool stop;
    bool fault;
    uint32_t fault_pc, fault_op;

    uint8_t *ram;
    uint32_t base, size;

    uint64_t icount;
    uint64_t counted;
    uint64_t bad_reads, bad_writes;
    uint32_t bad_pc, bad_addr;

    arm_svc_fn svc;
    void *user;
};

void arm_reset(arm_cpu *cpu, uint8_t *ram, uint32_t base, uint32_t size);
uint64_t arm_run(arm_cpu *cpu, uint64_t limit);

uint32_t arm_stray_read(arm_cpu *cpu, uint32_t addr);
void arm_stray_write(arm_cpu *cpu, uint32_t addr);

static inline uint32_t arm_r32(arm_cpu *cpu, uint32_t a)
{
    uint32_t o = (a & ~3u) - cpu->base, v;
    if (o > cpu->size - 4) return arm_stray_read(cpu, a);
    memcpy(&v, cpu->ram + o, 4);
    // ARMv5 rotates unaligned loads
    uint32_t s = (a & 3) * 8;
    return s ? v >> s | v << (32 - s) : v;
}
static inline uint32_t arm_r16(arm_cpu *cpu, uint32_t a)
{
    uint32_t o = (a & ~1u) - cpu->base;
    uint16_t v;
    if (o > cpu->size - 2) return arm_stray_read(cpu, a);
    memcpy(&v, cpu->ram + o, 2);
    return v;
}
static inline uint32_t arm_r8(arm_cpu *cpu, uint32_t a)
{
    uint32_t o = a - cpu->base;
    if (o >= cpu->size) return arm_stray_read(cpu, a);
    return cpu->ram[o];
}
static inline void arm_w32(arm_cpu *cpu, uint32_t a, uint32_t v)
{
    uint32_t o = (a & ~3u) - cpu->base;
    if (o > cpu->size - 4) { arm_stray_write(cpu, a); return; }
    memcpy(cpu->ram + o, &v, 4);
}
static inline void arm_w16(arm_cpu *cpu, uint32_t a, uint32_t v)
{
    uint32_t o = (a & ~1u) - cpu->base;
    uint16_t h = (uint16_t)v;
    if (o > cpu->size - 2) { arm_stray_write(cpu, a); return; }
    memcpy(cpu->ram + o, &h, 2);
}
static inline void arm_w8(arm_cpu *cpu, uint32_t a, uint32_t v)
{
    uint32_t o = a - cpu->base;
    if (o >= cpu->size) { arm_stray_write(cpu, a); return; }
    cpu->ram[o] = (uint8_t)v;
}

#endif
