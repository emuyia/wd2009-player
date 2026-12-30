#include "arm.h"

#define N1(x) case x:
#define N2(x) N1(x) N1((x) + 1)
#define N4(x) N2(x) N2((x) + 2)
#define N8(x) N4(x) N4((x) + 4)

void arm_reset(arm_cpu *cpu, uint8_t *ram, uint32_t base, uint32_t size)
{
    arm_svc_fn svc = cpu->svc;
    void *user = cpu->user;
    memset(cpu, 0, sizeof *cpu);
    cpu->svc = svc;
    cpu->user = user;
    cpu->ram = ram;
    cpu->base = base;
    cpu->size = size;
    cpu->zres = 1;
}

uint32_t arm_stray_read(arm_cpu *cpu, uint32_t addr)
{
    cpu->bad_reads++;
    cpu->bad_pc = cpu->r[15];
    cpu->bad_addr = addr;
    return 0;
}

void arm_stray_write(arm_cpu *cpu, uint32_t addr)
{
    cpu->bad_writes++;
    cpu->bad_pc = cpu->r[15];
    cpu->bad_addr = addr;
}

static inline bool cond_ok(const arm_cpu *cpu, uint32_t cond)
{
    bool n = cpu->nres >> 31, z = cpu->zres == 0, c = cpu->c, v = cpu->v;
    switch (cond) {
    case 0: return z;
    case 1: return !z;
    case 2: return c;
    case 3: return !c;
    case 4: return n;
    case 5: return !n;
    case 6: return v;
    case 7: return !v;
    case 8: return c && !z;
    case 9: return !c || z;
    case 10: return n == v;
    case 11: return n != v;
    case 12: return !z && n == v;
    case 13: return z || n != v;
    default: return true;
    }
}

static inline void set_nz(arm_cpu *cpu, uint32_t x) { cpu->nres = cpu->zres = x; }

static inline uint32_t add_flags(arm_cpu *cpu, uint32_t a, uint32_t b, uint32_t carry)
{
    uint64_t wide = (uint64_t)a + b + carry;
    uint32_t res = (uint32_t)wide;
    cpu->c = (uint32_t)(wide >> 32);
    cpu->v = (~(a ^ b) & (a ^ res)) >> 31;
    set_nz(cpu, res);
    return res;
}
static inline uint32_t sub_flags(arm_cpu *cpu, uint32_t a, uint32_t b)
{
    uint32_t res = a - b;
    cpu->c = a >= b;
    cpu->v = ((a ^ b) & (a ^ res)) >> 31;
    set_nz(cpu, res);
    return res;
}

static inline void branch_x(arm_cpu *cpu, uint32_t target)
{
    cpu->thumb = target & 1;
    cpu->r[15] = target & (cpu->thumb ? ~1u : ~3u);
}

static inline uint32_t asr32(uint32_t x, uint32_t n)
{
    uint32_t sign = 0u - (x >> 31);
    return n == 0 ? x : n >= 32 ? sign : x >> n | sign << (32 - n);
}
static inline uint32_t ror32(uint32_t x, uint32_t n)
{
    n &= 31;
    return n ? x >> n | x << (32 - n) : x;
}
static inline uint32_t sext(uint32_t x, unsigned bits)
{
    uint32_t m = 1u << (bits - 1);
    return ((x & ((m << 1) - 1)) ^ m) - m;
}

static uint32_t shift_reg(uint32_t type, uint32_t x, uint32_t n, uint32_t *carry)
{
    if (n == 0) return x;
    switch (type) {
    case 0:
        *carry = n <= 32 ? x >> (32 - n) & 1 : 0;
        return n < 32 ? x << n : 0;
    case 1:
        *carry = n <= 32 ? x >> (n - 1) & 1 : 0;
        return n < 32 ? x >> n : 0;
    case 2:
        *carry = n < 32 ? x >> (n - 1) & 1 : x >> 31;
        return asr32(x, n);
    default:
        *carry = x >> ((n - 1) & 31) & 1;
        return ror32(x, n);
    }
}

static void undefined(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    cpu->fault = true;
    cpu->fault_pc = pc;
    cpu->fault_op = op;
}

static void call_svc(arm_cpu *cpu, uint32_t number, uint64_t done)
{
    cpu->icount += done - cpu->counted;
    cpu->counted = done;
    cpu->svc(cpu->user, cpu, number);
}

static uint64_t run_thumb(arm_cpu *cpu, uint64_t limit)
{
    uint32_t *r = cpu->r;
    uint64_t done = 0;
    const uint32_t base = cpu->base, span = cpu->size - 2;
    const uint8_t *ram = cpu->ram;

    while (done < limit) {
        uint32_t pc = r[15], off = pc - base;
        uint16_t op;
        if (off > span) { undefined(cpu, pc, 0); return done; }
        memcpy(&op, ram + off, 2);
        r[15] = pc + 2;
        done++;

        uint32_t d = op & 7, s = op >> 3 & 7, n = op >> 6 & 7, imm5 = op >> 6 & 31;
        uint32_t hi = op >> 8 & 7, imm8 = op & 255;

        switch (op >> 8) {
        N8(0x00) // LSL imm
            if (imm5) { cpu->c = r[s] >> (32 - imm5) & 1; r[d] = r[s] << imm5; }
            else r[d] = r[s];
            set_nz(cpu, r[d]);
            break;
        N8(0x08) { // LSR imm
            uint32_t x = r[s];
            cpu->c = imm5 ? x >> (imm5 - 1) & 1 : x >> 31;
            r[d] = imm5 ? x >> imm5 : 0;
            set_nz(cpu, r[d]);
            break;
        }
        N8(0x10) { // ASR imm
            uint32_t x = r[s];
            cpu->c = imm5 ? x >> (imm5 - 1) & 1 : x >> 31;
            r[d] = asr32(x, imm5 ? imm5 : 32);
            set_nz(cpu, r[d]);
            break;
        }
        N2(0x18) r[d] = add_flags(cpu, r[s], r[n], 0); break;
        N2(0x1a) r[d] = sub_flags(cpu, r[s], r[n]); break;
        N2(0x1c) r[d] = add_flags(cpu, r[s], n, 0); break;
        N2(0x1e) r[d] = sub_flags(cpu, r[s], n); break;
        N8(0x20) r[hi] = imm8; set_nz(cpu, imm8); break;
        N8(0x28) sub_flags(cpu, r[hi], imm8); break;
        N8(0x30) r[hi] = add_flags(cpu, r[hi], imm8, 0); break;
        N8(0x38) r[hi] = sub_flags(cpu, r[hi], imm8); break;
        N4(0x40) { // ALU
            uint32_t a = r[d], b = r[s];
            switch (op >> 6 & 15) {
            case 0: r[d] = a & b; set_nz(cpu, r[d]); break;
            case 1: r[d] = a ^ b; set_nz(cpu, r[d]); break;
            case 2: case 3: case 4:
                r[d] = shift_reg((op >> 6 & 15) - 2, a, b & 255, &cpu->c);
                set_nz(cpu, r[d]);
                break;
            case 5: r[d] = add_flags(cpu, a, b, cpu->c); break;
            case 6: r[d] = add_flags(cpu, a, ~b, cpu->c); break;
            case 7: r[d] = shift_reg(3, a, b & 255, &cpu->c); set_nz(cpu, r[d]); break;
            case 8: set_nz(cpu, a & b); break;
            case 9: r[d] = sub_flags(cpu, 0, b); break;
            case 10: sub_flags(cpu, a, b); break;
            case 11: add_flags(cpu, a, b, 0); break;
            case 12: r[d] = a | b; set_nz(cpu, r[d]); break;
            case 13: r[d] = a * b; set_nz(cpu, r[d]); break;
            case 14: r[d] = a & ~b; set_nz(cpu, r[d]); break;
            case 15: r[d] = ~b; set_nz(cpu, r[d]); break;
            }
            break;
        }
        N1(0x44) N1(0x45) N1(0x46) { // high-register ADD, CMP, MOV
            uint32_t hd = d | (op >> 4 & 8), hs = op >> 3 & 15;
            uint32_t a = hd == 15 ? pc + 4 : r[hd], b = hs == 15 ? pc + 4 : r[hs];
            uint32_t kind = op >> 8 & 3;
            if (kind == 1) { sub_flags(cpu, a, b); break; }
            uint32_t res = kind == 0 ? a + b : b;
            r[hd] = hd == 15 ? res & ~1u : res;
            break;
        }
        N1(0x47) { // BX, BLX
            uint32_t hs = op >> 3 & 15, target = hs == 15 ? pc + 4 : r[hs];
            if (op & 0x80) r[14] = (pc + 2) | 1;
            branch_x(cpu, target);
            if (!cpu->thumb) return done;
            break;
        }
        N8(0x48) r[hi] = arm_r32(cpu, ((pc + 4) & ~3u) + imm8 * 4); break;
        N2(0x50) arm_w32(cpu, r[s] + r[n], r[d]); break;
        N2(0x52) arm_w16(cpu, r[s] + r[n], r[d]); break;
        N2(0x54) arm_w8(cpu, r[s] + r[n], r[d]); break;
        N2(0x56) r[d] = sext(arm_r8(cpu, r[s] + r[n]), 8); break;
        N2(0x58) r[d] = arm_r32(cpu, r[s] + r[n]); break;
        N2(0x5a) r[d] = arm_r16(cpu, r[s] + r[n]); break;
        N2(0x5c) r[d] = arm_r8(cpu, r[s] + r[n]); break;
        N2(0x5e) r[d] = sext(arm_r16(cpu, r[s] + r[n]), 16); break;
        N8(0x60) arm_w32(cpu, r[s] + imm5 * 4, r[d]); break;
        N8(0x68) r[d] = arm_r32(cpu, r[s] + imm5 * 4); break;
        N8(0x70) arm_w8(cpu, r[s] + imm5, r[d]); break;
        N8(0x78) r[d] = arm_r8(cpu, r[s] + imm5); break;
        N8(0x80) arm_w16(cpu, r[s] + imm5 * 2, r[d]); break;
        N8(0x88) r[d] = arm_r16(cpu, r[s] + imm5 * 2); break;
        N8(0x90) arm_w32(cpu, r[13] + imm8 * 4, r[hi]); break;
        N8(0x98) r[hi] = arm_r32(cpu, r[13] + imm8 * 4); break;
        N8(0xa0) r[hi] = ((pc + 4) & ~3u) + imm8 * 4; break;
        N8(0xa8) r[hi] = r[13] + imm8 * 4; break;
        N1(0xb0)
            if (op & 0x80) r[13] -= (op & 127) * 4;
            else r[13] += (op & 127) * 4;
            break;
        N2(0xb4) { // PUSH
            uint32_t count = 0, a;
            for (uint32_t m = op & 0x1ff; m; m &= m - 1) count++;
            a = r[13] - count * 4;
            r[13] = a;
            for (int i = 0; i < 8; i++)
                if (op >> i & 1) { arm_w32(cpu, a, r[i]); a += 4; }
            if (op & 0x100) arm_w32(cpu, a, r[14]);
            break;
        }
        N2(0xbc) { // POP
            uint32_t a = r[13];
            for (int i = 0; i < 8; i++)
                if (op >> i & 1) { r[i] = arm_r32(cpu, a); a += 4; }
            if (op & 0x100) {
                uint32_t target = arm_r32(cpu, a);
                r[13] = a + 4;
                branch_x(cpu, target);
                if (!cpu->thumb) return done;
            } else {
                r[13] = a;
            }
            break;
        }
        N8(0xc0) { // STMIA
            uint32_t a = r[hi];
            for (int i = 0; i < 8; i++)
                if (op >> i & 1) { arm_w32(cpu, a, r[i]); a += 4; }
            r[hi] = a;
            break;
        }
        N8(0xc8) { // LDMIA
            uint32_t a = r[hi];
            for (int i = 0; i < 8; i++)
                if (op >> i & 1) { r[i] = arm_r32(cpu, a); a += 4; }
            if (!(op >> hi & 1)) r[hi] = a;
            break;
        }
        N8(0xd0) N4(0xd8) N2(0xdc)
            if (cond_ok(cpu, op >> 8 & 15)) r[15] = pc + 4 + sext(imm8, 8) * 2;
            break;
        N1(0xdf)
            call_svc(cpu, imm8, done);
            if (cpu->stop || cpu->fault || !cpu->thumb) return done;
            break;
        N8(0xe0) r[15] = pc + 4 + sext(op & 0x7ff, 11) * 2; break;
        N8(0xf0) r[14] = pc + 4 + (sext(op & 0x7ff, 11) << 12); break;
        N8(0xf8) {
            uint32_t target = r[14] + (op & 0x7ff) * 2;
            r[14] = (pc + 2) | 1;
            r[15] = target & ~1u;
            break;
        }
        N8(0xe8) { // BLX suffix
            uint32_t target = r[14] + (op & 0x7ff) * 2;
            if (op & 1) { undefined(cpu, pc, op); return done; }
            r[14] = (pc + 2) | 1;
            r[15] = target & ~3u;
            cpu->thumb = false;
            return done;
        }
        default:
            undefined(cpu, pc, op);
            return done;
        }
    }
    return done;
}

#define REG(i) ((i) == 15 ? pc + 8 : r[i])

static uint32_t read_cpsr(const arm_cpu *cpu)
{
    return (cpu->nres & 0x80000000u) | (uint32_t)(cpu->zres == 0) << 30 | cpu->c << 29 |
           cpu->v << 28 | cpu->q << 27 | (uint32_t)cpu->thumb << 5 | 0x10;
}

static void write_cpsr_flags(arm_cpu *cpu, uint32_t x)
{
    cpu->nres = x & 0x80000000u;
    cpu->zres = !(x >> 30 & 1);
    cpu->c = x >> 29 & 1;
    cpu->v = x >> 28 & 1;
    cpu->q = x >> 27 & 1;
}

static uint32_t saturate(arm_cpu *cpu, int64_t x)
{
    if (x > INT32_MAX) { cpu->q = 1; return 0x7fffffffu; }
    if (x < INT32_MIN) { cpu->q = 1; return 0x80000000u; }
    return (uint32_t)x;
}

static int64_t s32(uint32_t x) { return (int64_t)(int32_t)x; }

static void arm_extra(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    uint32_t *r = cpu->r;
    uint32_t rn = op >> 16 & 15, rd = op >> 12 & 15, rs = op >> 8 & 15, rm = op & 15;

    if ((op & 0xf0) == 0x90) {
        if ((op & 0x0fc00000) == 0) { // MUL, MLA
            uint32_t res = r[rm] * r[rs] + (op >> 21 & 1 ? r[rd] : 0);
            r[rn] = res;
            if (op >> 20 & 1) set_nz(cpu, res);
        } else if ((op & 0x0f800000) == 0x00800000) { // UMULL, UMLAL, SMULL, SMLAL
            uint64_t res = op >> 22 & 1 ? (uint64_t)(s32(r[rm]) * s32(r[rs]))
                                        : (uint64_t)r[rm] * r[rs];
            if (op >> 21 & 1) res += (uint64_t)r[rn] << 32 | r[rd];
            r[rd] = (uint32_t)res;
            r[rn] = (uint32_t)(res >> 32);
            if (op >> 20 & 1) {
                cpu->nres = r[rn];
                cpu->zres = r[rn] | r[rd];
            }
        } else if ((op & 0x0fb00ff0) == 0x01000090) { // SWP, SWPB
            uint32_t a = REG(rn), old;
            if (op >> 22 & 1) { old = arm_r8(cpu, a); arm_w8(cpu, a, r[rm]); }
            else { old = arm_r32(cpu, a); arm_w32(cpu, a, r[rm]); }
            r[rd] = old;
        } else {
            undefined(cpu, pc, op);
        }
        return;
    }

    uint32_t kind = op >> 5 & 3; // 1 halfword, 2 signed byte, 3 signed halfword
    bool pre = op >> 24 & 1, up = op >> 23 & 1, load = op >> 20 & 1;
    uint32_t offset = op >> 22 & 1 ? (op >> 4 & 0xf0) | rm : r[rm];
    uint32_t start = REG(rn), moved = up ? start + offset : start - offset;
    uint32_t a = pre ? moved : start;

    if (load) {
        uint32_t x = kind == 1 ? arm_r16(cpu, a)
                   : kind == 2 ? sext(arm_r8(cpu, a), 8) : sext(arm_r16(cpu, a), 16);
        if (!pre || op >> 21 & 1) r[rn] = moved;
        r[rd] = x;
    } else if (kind == 1) {
        arm_w16(cpu, a, REG(rd));
        if (!pre || op >> 21 & 1) r[rn] = moved;
    } else if (rd & 1) {
        undefined(cpu, pc, op);
    } else if (kind == 2) { // LDRD
        uint32_t lo = arm_r32(cpu, a), hi = arm_r32(cpu, a + 4);
        if (!pre || op >> 21 & 1) r[rn] = moved;
        r[rd] = lo;
        r[rd + 1] = hi;
    } else { // STRD
        arm_w32(cpu, a, r[rd]);
        arm_w32(cpu, a + 4, r[rd + 1]);
        if (!pre || op >> 21 & 1) r[rn] = moved;
    }
}

static void arm_misc(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    uint32_t *r = cpu->r;
    uint32_t rn = op >> 16 & 15, rd = op >> 12 & 15, rs = op >> 8 & 15, rm = op & 15;
    uint32_t kind = op >> 21 & 3;

    if (op >> 25 & 1) { // MSR immediate
        if (kind & 1 && !(op >> 22 & 1) && op >> 19 & 1)
            write_cpsr_flags(cpu, ror32(op & 255, rs * 2));
        return;
    }
    if (op & 0x80) { // SMLAxy, SMLAWy, SMLALxy, SMULxy, SMULWy
        int64_t y = s32(op >> 6 & 1 ? asr32(r[rs], 16) : sext(r[rs], 16));
        int64_t x = s32(op >> 5 & 1 ? asr32(r[rm], 16) : sext(r[rm], 16));
        if (kind == 1) {
            uint32_t res = (uint32_t)(uint64_t)((s32(r[rm]) * y) >> 16);
            if (!(op >> 5 & 1)) {
                int64_t sum = s32(res) + s32(r[rd]);
                if (sum != s32((uint32_t)sum)) cpu->q = 1;
                res = (uint32_t)sum;
            }
            r[rn] = res;
        } else if (kind == 2) {
            uint64_t acc = ((uint64_t)r[rn] << 32 | r[rd]) + (uint64_t)(x * y);
            r[rd] = (uint32_t)acc;
            r[rn] = (uint32_t)(acc >> 32);
        } else {
            int64_t res = x * y;
            if (kind == 0) {
                res += s32(r[rd]);
                if (res != s32((uint32_t)res)) cpu->q = 1;
            }
            r[rn] = (uint32_t)res;
        }
        return;
    }
    switch (op >> 4 & 7) {
    case 0:
        if (kind & 1) { // MSR
            if (!(op >> 22 & 1) && op >> 19 & 1) write_cpsr_flags(cpu, r[rm]);
        } else {
            r[rd] = read_cpsr(cpu);
        }
        return;
    case 1:
        if (kind == 1) { branch_x(cpu, REG(rm)); return; }
        if (kind == 3) { r[rd] = r[rm] ? (uint32_t)__builtin_clz(r[rm]) : 32; return; }
        break;
    case 3:
        if (kind == 1) {
            uint32_t target = REG(rm);
            r[14] = pc + 4;
            branch_x(cpu, target);
            return;
        }
        break;
    case 5: { // QADD, QSUB, QDADD, QDSUB
        int64_t b = s32(r[rn]);
        if (kind & 2) b = s32(saturate(cpu, b * 2));
        r[rd] = saturate(cpu, kind & 1 ? s32(r[rm]) - b : s32(r[rm]) + b);
        return;
    }
    default:
        break;
    }
    undefined(cpu, pc, op);
}

static void arm_data(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    uint32_t *r = cpu->r;
    uint32_t rn = op >> 16 & 15, rd = op >> 12 & 15, rm = op & 15;
    uint32_t carry = cpu->c, b, a;
    bool s = op >> 20 & 1;

    if (op >> 25 & 1) {
        uint32_t rot = op >> 7 & 30;
        b = ror32(op & 255, rot);
        if (rot) carry = b >> 31;
        a = REG(rn);
    } else if (op >> 4 & 1) { // r15 reads as pc + 12
        uint32_t x = rm == 15 ? pc + 12 : r[rm];
        b = shift_reg(op >> 5 & 3, x, r[op >> 8 & 15] & 255, &carry);
        a = rn == 15 ? pc + 12 : r[rn];
    } else {
        uint32_t x = REG(rm), n = op >> 7 & 31, type = op >> 5 & 3;
        if (n) {
            b = shift_reg(type, x, n, &carry);
        } else if (type == 0) {
            b = x;
        } else if (type == 3) { // RRX
            b = x >> 1 | cpu->c << 31;
            carry = x & 1;
        } else {
            b = shift_reg(type, x, 32, &carry);
        }
        a = REG(rn);
    }

    uint32_t opcode = op >> 21 & 15, res;
    if (s && rd != 15) {
        switch (opcode) {
        case 0: case 8: res = a & b; goto logical;
        case 1: case 9: res = a ^ b; goto logical;
        case 2: case 10: res = sub_flags(cpu, a, b); break;
        case 3: res = sub_flags(cpu, b, a); break;
        case 4: case 11: res = add_flags(cpu, a, b, 0); break;
        case 5: res = add_flags(cpu, a, b, cpu->c); break;
        case 6: res = add_flags(cpu, a, ~b, cpu->c); break;
        case 7: res = add_flags(cpu, b, ~a, cpu->c); break;
        case 12: res = a | b; goto logical;
        case 13: res = b; goto logical;
        case 14: res = a & ~b; goto logical;
        default: res = ~b;
        logical:
            cpu->c = carry;
            set_nz(cpu, res);
            break;
        }
        if (opcode < 8 || opcode > 11) r[rd] = res;
        return;
    }
    switch (opcode) {
    case 0: res = a & b; break;
    case 1: res = a ^ b; break;
    case 2: res = a - b; break;
    case 3: res = b - a; break;
    case 4: res = a + b; break;
    case 5: res = a + b + cpu->c; break;
    case 6: res = a - b - !cpu->c; break;
    case 7: res = b - a - !cpu->c; break;
    case 12: res = a | b; break;
    case 13: res = b; break;
    case 14: res = a & ~b; break;
    case 15: res = ~b; break;
    default: undefined(cpu, pc, op); return;
    }
    r[rd] = rd == 15 ? res & ~3u : res;
}

static void arm_transfer(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    uint32_t *r = cpu->r;
    uint32_t rn = op >> 16 & 15, rd = op >> 12 & 15;
    bool pre = op >> 24 & 1, up = op >> 23 & 1, byte = op >> 22 & 1, load = op >> 20 & 1;
    uint32_t offset;

    if (op >> 25 & 1) {
        uint32_t n = op >> 7 & 31, type = op >> 5 & 3, x = r[op & 15], ignored = 0;
        if (op >> 4 & 1) { undefined(cpu, pc, op); return; }
        if (n || type == 0) offset = shift_reg(type, x, n, &ignored);
        else if (type == 3) offset = x >> 1 | cpu->c << 31;
        else offset = shift_reg(type, x, 32, &ignored);
    } else {
        offset = op & 0xfff;
    }
    uint32_t start = REG(rn), moved = up ? start + offset : start - offset;
    uint32_t a = pre ? moved : start;
    if (load) {
        uint32_t x = byte ? arm_r8(cpu, a) : arm_r32(cpu, a);
        if (!pre || op >> 21 & 1) r[rn] = moved;
        if (rd == 15) branch_x(cpu, x);
        else r[rd] = x;
    } else {
        uint32_t x = rd == 15 ? pc + 12 : r[rd];
        if (byte) arm_w8(cpu, a, x);
        else arm_w32(cpu, a, x);
        if (!pre || op >> 21 & 1) r[rn] = moved;
    }
}

static void arm_block(arm_cpu *cpu, uint32_t pc, uint32_t op)
{
    uint32_t *r = cpu->r;
    uint32_t rn = op >> 16 & 15, list = op & 0xffff, count = 0;
    bool pre = op >> 24 & 1, up = op >> 23 & 1, wb = op >> 21 & 1, load = op >> 20 & 1;
    for (uint32_t m = list; m; m &= m - 1) count++;
    uint32_t start = r[rn], end = up ? start + count * 4 : start - count * 4;
    uint32_t a = up ? start : end;
    if (pre == up) a += 4;
    if (load) {
        uint32_t target = 0;
        if (wb) r[rn] = end;
        for (int i = 0; i < 16; i++) {
            if (!(list >> i & 1)) continue;
            uint32_t x = arm_r32(cpu, a & ~3u);
            a += 4;
            if (i == 15) target = x;
            else r[i] = x;
        }
        if (list >> 15) branch_x(cpu, target);
    } else {
        for (int i = 0; i < 16; i++) {
            if (!(list >> i & 1)) continue;
            arm_w32(cpu, a & ~3u, i == 15 ? pc + 12 : r[i]);
            a += 4;
        }
        if (wb) r[rn] = end;
    }
}

static uint64_t run_arm(arm_cpu *cpu, uint64_t limit)
{
    uint32_t *r = cpu->r;
    uint64_t done = 0;

    while (done < limit) {
        uint32_t pc = r[15], off = pc - cpu->base, op;
        if (off > cpu->size - 4) { undefined(cpu, pc, 0); return done; }
        memcpy(&op, cpu->ram + off, 4);
        r[15] = pc + 4;
        done++;

        uint32_t cond = op >> 28;
        if (cond == 15) {
            if ((op & 0x0e000000) == 0x0a000000) { // BLX immediate
                r[14] = pc + 4;
                r[15] = pc + 8 + (sext(op & 0xffffff, 24) << 2) + (op >> 23 & 2);
                cpu->thumb = true;
                return done;
            }
            if ((op & 0x0d70f000) == 0x0550f000) continue; // PLD
            undefined(cpu, pc, op);
            return done;
        }
        if (cond != 14 && !cond_ok(cpu, cond)) continue;

        switch (op >> 25 & 7) {
        case 0:
            if ((op & 0x90) == 0x90) { arm_extra(cpu, pc, op); break; }
            // fall through
        case 1:
            if ((op & 0x01900000) == 0x01000000) arm_misc(cpu, pc, op);
            else arm_data(cpu, pc, op);
            break;
        case 2: case 3:
            arm_transfer(cpu, pc, op);
            break;
        case 4:
            arm_block(cpu, pc, op);
            break;
        case 5:
            if (op >> 24 & 1) r[14] = pc + 4;
            r[15] = pc + 8 + (sext(op & 0xffffff, 24) << 2);
            break;
        case 7:
            if (op >> 24 & 1) {
                call_svc(cpu, op & 0xffffff, done);
                if (cpu->stop) return done;
                break;
            }
            // fall through
        default: // coprocessor
            undefined(cpu, pc, op);
            break;
        }
        if (cpu->thumb || cpu->fault) return done;
    }
    return done;
}

uint64_t arm_run(arm_cpu *cpu, uint64_t limit)
{
    uint64_t done = 0;
    cpu->stop = false;
    while (done < limit && !cpu->stop && !cpu->fault) {
        cpu->counted = 0;
        uint64_t n = cpu->thumb ? run_thumb(cpu, limit - done) : run_arm(cpu, limit - done);
        cpu->icount += n - cpu->counted;
        done += n;
    }
    return done;
}
