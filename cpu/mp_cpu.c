#include "mp_cpu.h"

#include <stdbool.h>
#include <string.h>

_Static_assert(offsetof(mp_cpu, x) == 0 && offsetof(mp_cpu, sp) == 31 * 8,
               "ARM64 emitter requires contiguous 64-bit guest register slots");

enum opcode {
    MOVE_WIDE, MOVE_REG, ARITH_IMM, ARITH_REG, ARITH_UXTW, LOGICAL_REG, UBFM, MUL, NOP,
    BRANCH, COMPARE_BRANCH, RETURN, SERVICE, UNKNOWN,
    TRANSFER, CALL, SUB_FLAGS, SUB_FLAGS_REG, COND_BRANCH, PC_RELATIVE, BRANCH_REG, CALL_REG,
    READ_TPIDR, WRITE_TPIDR, READ_TPIDRRO, TRANSFER_PAIR, TRANSFER_IMM9, LDRB_REG,
    TEST_BRANCH, LOGICAL_IMM, LDR_LITERAL_W, TST_IMM_W, CCMP_REG_X
};
enum { BLOCK_LIMIT = 64, ZERO = 31, TEMP = 9, RHS = 10 };

static uint32_t read_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static enum opcode decode(uint32_t w)
{
    if ((w & 0x1f800000u) == 0x12800000u) {
        if (((w >> 29) & 3) == 1 || ((w >> 31) == 0 && ((w >> 22) & 1)))
            return UNKNOWN;
        return MOVE_WIDE;
    }
    if ((w & 0x7fe0ffe0u) == 0x2a0003e0u) return MOVE_REG;
    if ((w & 0x3f800000u) == 0x11000000u) return ARITH_IMM;
    /* Non-flag ADD/SUB, LSL only. Bit 21 excludes extended-register
       operands and bit 15 must be zero for W-register shifts. */
    if ((w & 0x3fe00000u) == 0x0b000000u) {
        if (!(w >> 31) && (w & (1u << 15))) return UNKNOWN;
        return ARITH_REG;
    }
    /* Only X ADD/SUB with Wm zero-extended before shifting. Unlike
       shifted-register ADD/SUB, Rn/Rd=31 denote SP, but Rm=31 is WZR. */
    if ((w & 0xbfe0e000u) == 0x8b204000u && ((w >> 10) & 7) <= 4)
        return ARITH_UXTW;
    /* AND, ORR, EOR with LSL and N=0 only; MOV alias handled above.
       opc=3 sets flags; W instructions reserve imm6[5]. */
    if ((w & 0x1fe00000u) == 0x0a000000u) {
        if (((w >> 29) & 3) == 3 || (!(w >> 31) && (w & (1u << 15))))
            return UNKNOWN;
        return LOGICAL_REG;
    }
    /* MUL is MADD with Ra=ZR. Other three-source operations stay excluded. */
    if ((w & 0x7fe0fc00u) == 0x1b007c00u) return MUL;
    /* Unsigned bitfield only: sf and N must match; W reserves bit 5
       in both immediates. Exclude SBFM and the merging BFM family. */
    if ((w & 0x7f800000u) == 0x53000000u) {
        const unsigned wide = w >> 31;
        if (((w >> 22) & 1) != wide || (!wide && (w & 0x00208000u))) return UNKNOWN;
        return UBFM;
    }
    if (w == 0xd503201fu) return NOP;
    if ((w & 0xfc000000u) == 0x14000000u) return BRANCH;
    if ((w & 0x7e000000u) == 0x34000000u) return COMPARE_BRANCH;
    if (w == 0xd65f03c0u) return RETURN;
    if (w == 0xd4001001u) return SERVICE;
    return UNKNOWN;
}

static bool arithmetic(enum opcode op)
{
    return op == MOVE_WIDE || op == MOVE_REG || op == ARITH_IMM ||
           op == ARITH_REG || op == ARITH_UXTW || op == LOGICAL_REG ||
           op == UBFM || op == MUL || op == NOP;
}

static uint64_t reg(const mp_cpu *c, unsigned r)
{
    return r == ZERO ? 0 : c->x[r];
}

static uint64_t narrowed(uint64_t value, uint32_t w)
{
    return (w >> 31) != 0 ? value : value & UINT32_MAX;
}

static void interpret(mp_cpu *c, uint32_t w, enum opcode op)
{
    const unsigned d = w & 31, n = (w >> 5) & 31, m = (w >> 16) & 31;
    uint64_t v;
    if (op == NOP) return;
    if (op == MOVE_WIDE) {
        unsigned shift = ((w >> 21) & 3) * 16;
        v = (uint64_t)((w >> 5) & 65535) << shift;
        if (((w >> 29) & 3) == 0) v = ~v;
        if (((w >> 29) & 3) == 3)
            v |= reg(c, d) & ~(UINT64_C(65535) << shift);
    } else if (op == MOVE_REG) {
        v = reg(c, m);
    } else if (op == UBFM) {
        const unsigned bits = (w >> 31) ? 64 : 32;
        const unsigned r = (w >> 16) & 63, s = (w >> 10) & 63;
        /* Extract [s:r] at bit zero, or place [s:0] at bit (bits-r).
           Shift counts stay below 64, even for a full-width field. */
        const uint64_t source = reg(c, n);
        if (r <= s) v = (source >> r) & (UINT64_MAX >> (63 - (s - r)));
        else v = (source & (UINT64_MAX >> (63 - s))) << (bits - r);
    } else if (op == MUL) {
        /* The low product wraps naturally; narrowed() clears W's high half. */
        v = reg(c, n) * reg(c, m);
    } else if (op == ARITH_UXTW) {
        const uint64_t lhs = n == ZERO ? c->sp : reg(c, n);
        const uint64_t rhs = (reg(c, m) & UINT32_MAX) << ((w >> 10) & 7);
        v = (w & (1u << 30)) ? lhs - rhs : lhs + rhs;
    } else if (op == LOGICAL_REG) {
        /* A left shift cannot move upper X bits into a W result. */
        const unsigned shift = (w >> 10) & 63;
        const uint64_t lhs = reg(c, n), rhs = reg(c, m) << shift;
        const unsigned opc = (w >> 29) & 3;
        if (opc == 0) v = lhs & rhs;
        else if (opc == 1) v = lhs | rhs;
        else v = lhs ^ rhs;
    } else {
        bool imm = op == ARITH_IMM;
        uint64_t lhs = imm && n == ZERO ? c->sp : reg(c, n);
        unsigned shift = imm ? ((w & (1u << 22)) ? 12 : 0) : ((w >> 10) & 63);
        uint64_t rhs = (imm ? (uint64_t)((w >> 10) & 4095) : reg(c, m)) << shift;
        v = (w & (1u << 30)) ? lhs - rhs : lhs + rhs;
    }
    if (d != ZERO) c->x[d] = narrowed(v, w);
    else if (op == ARITH_IMM || op == ARITH_UXTW) c->sp = narrowed(v, w);
}

/* Sign extension in unsigned arithmetic avoids shifting a negative value. */
static uint64_t sign_extend(uint32_t imm, unsigned bits)
{
    uint64_t sign = UINT64_C(1) << (bits - 1);
    return ((uint64_t)imm ^ sign) - sign;
}

static uint64_t displacement(uint32_t imm, unsigned bits)
{
    return sign_extend(imm, bits) * 4;
}

static bool compare_branch_taken(const mp_cpu *cpu, uint32_t w)
{
    bool nonzero = narrowed(reg(cpu, w & 31), w) != 0;
    return nonzero == ((w & (1u << 24)) != 0);
}

/* The caller has already validated every instruction and bounded the block.
   A declined block retires exactly once, under the reference interpreter. */
static void run_block(mp_cpu *cpu, const uint8_t *text, size_t count,
                      mp_cpu_backend backend, void *context)
{
    mp_cpu result = *cpu;
    if (backend(context, &result, text, count * 4) == 1) {
        /* Only the arithmetic register bank belongs to the backend. */
        memcpy(cpu->x, result.x, sizeof cpu->x);
        cpu->sp = result.sp;
    } else {
        for (size_t i = 0; i < count; ++i) {
            const uint32_t w = read_word(text + i * 4);
            interpret(cpu, w, decode(w));
        }
    }
    cpu->pc += count * 4;
}

mp_cpu_stop mp_cpu_run_with_backend(mp_cpu *cpu, const uint8_t *text, size_t size,
                                    uint64_t guest_base, size_t budget,
                                    mp_cpu_backend backend, void *context)
{
    if (!cpu || !text || !size || (size & 3) || (guest_base & 3) ||
        size > UINT64_MAX - guest_base)
        return MP_CPU_FAULT;

    while (budget) {
        if (cpu->pc < guest_base || (cpu->pc & 3) || cpu->pc - guest_base >= size)
            return MP_CPU_FAULT;
        size_t offset = (size_t)(cpu->pc - guest_base);
        uint32_t w = read_word(text + offset);
        enum opcode op = decode(w);
        if (arithmetic(op)) {
            size_t count = 1;
            if (backend) {
                while (count < BLOCK_LIMIT && count < budget &&
                       count < (size - offset) / 4 &&
                       arithmetic(decode(read_word(text + offset + count * 4))))
                    ++count;
                run_block(cpu, text + offset, count, backend, context);
            } else {
                interpret(cpu, w, op);
                cpu->pc += 4;
            }
            budget -= count;
            continue;
        }
        --budget;
        switch (op) {
        case SERVICE:
            cpu->pc += 4;
            return MP_CPU_SVC;
        case RETURN:
            if (cpu->x[30] == 0) return MP_CPU_EXIT;
            cpu->pc = cpu->x[30];
            break;
        case BRANCH:
            cpu->pc += displacement(w & 0x03ffffffu, 26);
            break;
        case COMPARE_BRANCH: {
            cpu->pc += compare_branch_taken(cpu, w)
                       ? displacement((w >> 5) & 0x7ffffu, 19) : 4;
            break;
        }
        default:
            return MP_CPU_UNSUPPORTED;
        }
    }
    return MP_CPU_LIMIT;
}

mp_cpu_stop mp_cpu_run(mp_cpu *cpu, const uint8_t *text, size_t size,
                       uint64_t guest_base, size_t budget)
{
    return mp_cpu_run_with_backend(cpu, text, size, guest_base, budget, NULL, NULL);
}

/* Mapped-only opcodes never reach the arithmetic backend or emitter. */
static enum opcode decode_mapped(uint32_t w)
{
    if ((w & 0xffffffe0u) == 0xd53bd040u) return READ_TPIDR;
    if ((w & 0xffffffe0u) == 0xd51bd040u) return WRITE_TPIDR;
    if ((w & 0xffffffe0u) == 0xd53bd060u) return READ_TPIDRRO;
    /* LDR Wt, literal only. X, sign-extending, SIMD and prefetch stay out. */
    if ((w & 0xff000000u) == 0x18000000u) return LDR_LITERAL_W;
    if ((w & 0x3f800000u) == 0x39000000u) return TRANSFER;
    /* Scalar LDRB (register) only. Require option<1>; sub-word index
       extensions, STRB, sign-extending loads and atomics stay out. */
    if ((w & 0xffe04c00u) == 0x38604800u) return LDRB_REG;
    /* Scalar unsigned data, signed byte offset. Bit 21 excludes register
       offsets and atomics; mode 2 is the separate unprivileged family. */
    if ((w & 0x3fa00000u) == 0x38000000u) {
        const unsigned mode = (w >> 10) & 3, n = (w >> 5) & 31;
        if (mode == 2 || (mode && n != ZERO && n == (w & 31))) return UNKNOWN;
        return TRANSFER_IMM9;
    }
    /* Integer W/X pairs only: exclude non-temporal, signed or SIMD variants. */
    if ((w & 0x7e000000u) == 0x28000000u && ((w >> 23) & 3)) {
        const unsigned t = w & 31, t2 = (w >> 10) & 31, n = (w >> 5) & 31;
        /* Don't guess the result of constrained-unpredictable overlaps. */
        if ((w & (1u << 22)) && t == t2) return UNKNOWN;
        if ((w & (1u << 23)) && n != ZERO && (n == t || n == t2)) return UNKNOWN;
        return TRANSFER_PAIR;
    }
    if ((w & 0xfc000000u) == 0x94000000u) return CALL;
    if ((w & 0x1f000000u) == 0x10000000u) return PC_RELATIVE;
    if ((w & 0xfffffc1fu) == 0xd61f0000u) return BRANCH_REG;
    if ((w & 0xfffffc1fu) == 0xd63f0000u) return CALL_REG;
    if ((w & 0xfffffc1fu) == 0xd65f0000u) return RETURN;
    if ((w & 0x7f800000u) == 0x71000000u) return SUB_FLAGS;
    /* SUBS/CMP shifted register. Exclude extended operands, reserved
       shift kind 3, and W shifts at or above 32. */
    if ((w & 0x7f200000u) == 0x6b000000u) {
        if (((w >> 22) & 3) == 3 || (!(w >> 31) && (w & (1u << 15)))) return UNKNOWN;
        return SUB_FLAGS_REG;
    }
    /* CCMP Xn, Xm, #nzcv, cond: not the immediate, W or CCMN forms. */
    if ((w & 0xffe00c10u) == 0xfa400000u) return CCMP_REG_X;
    if ((w & 0xff000010u) == 0x54000000u) return COND_BRANCH;
    if ((w & 0x7e000000u) == 0x36000000u) return TEST_BRANCH;
    /* ANDS WZR, Wn, #imm (TST Wn, #imm); no other ANDS form. */
    if ((w & 0xffc0001fu) == 0x7200001fu) return TST_IMM_W;
    /* opc=0,1 only: ordinary AND / ORR, not EOR or other ANDS. */
    if ((w & 0x5f800000u) == 0x12000000u) return LOGICAL_IMM;
    return decode(w);
}

/* A64 logical immediates encode a rotated run of ones repeated across
   the word. Zero is never encodable, so it signals a reserved encoding. */
static uint64_t logical_mask(uint32_t w)
{
    const unsigned n = (w >> 22) & 1, s = (w >> 10) & 63;
    const unsigned selector = (n << 6) | (63 ^ s);
    if ((n && !(w >> 31)) || selector < 2) return 0;
    unsigned width = 64;
    while (width > selector) width >>= 1;
    const unsigned ones = (s & (width - 1)) + 1;
    if (ones == width) return 0;

    /* Replicate before rotating. All shifts are strictly less than 64. */
    uint64_t mask = (UINT64_C(1) << ones) - 1;
    for (unsigned size = width; size < 64; size *= 2) mask |= mask << size;
    const unsigned rotate = (w >> 16) & (width - 1);
    return rotate ? (mask >> rotate) | (mask << (64 - rotate)) : mask;
}

static bool transfer(mp_cpu *cpu, uint32_t w, enum opcode op, mp_cpu_access read,
                     mp_cpu_access write, void *context)
{
    const bool pair = op == TRANSFER_PAIR;
    const unsigned data[] = {w & 31, (w >> 10) & 31};
    const unsigned n = (w >> 5) & 31, scale = pair ? 2 + (w >> 31) : w >> 30;
    const size_t size = 1u << scale;
    const size_t count = pair ? 2 : 1, length = count * size;
    const uint64_t base = n == ZERO ? cpu->sp : reg(cpu, n);
    /* Mode 1 = post-indexed, 3 = pre-indexed. Both even modes are
       offset-only. The scalar imm9 is in bytes, not register-sized units. */
    unsigned mode;
    uint64_t offset;
    bool signed_offset = true;
    if (op == LDRB_REG) {
        /* UXTW, LSL, SXTW, SXTX. Both S encodings shift by zero for
           bytes. XZR/WZR is zero, even if the base register is SP. */
        const unsigned option = (w >> 13) & 7;
        const uint64_t index = reg(cpu, (w >> 16) & 31);
        mode = 2;
        signed_offset = (option & 4) != 0;
        if (option & 1) offset = index;
        else if (signed_offset) offset = sign_extend((uint32_t)index, 32);
        else offset = (uint32_t)index;
    } else if (op == TRANSFER_IMM9) {
        mode = (w >> 10) & 3;
        offset = sign_extend((w >> 12) & 511, 9);
    } else {
        mode = pair ? (w >> 23) & 3 : 2;
        const uint64_t units = pair ? sign_extend((w >> 15) & 127, 7) : (w >> 10) & 4095;
        offset = units << scale;
    }
    const uint64_t adjusted = base + offset;
    const bool negative = signed_offset && (offset >> 63);
    if ((n == ZERO && (base & 15)) || (negative ? adjusted > base : adjusted < base))
        return false;
    const uint64_t address = mode == 1 ? base : adjusted;
    if (length - 1 > UINT64_MAX - address) return false;

    /* Validate the entire span, even across pages, before any writeback. */
    uint8_t bytes[16] = {0};
    if (w & (1u << 22)) {
        if (!read || read(context, address, bytes, length) != 1) return false;
        for (size_t j = 0; j < count; ++j) {
            uint64_t result = 0;
            for (size_t i = 0; i < size; ++i)
                result |= (uint64_t)bytes[j * size + i] << (8 * i);
            if (data[j] != ZERO) cpu->x[data[j]] = result;
        }
    } else {
        for (size_t j = 0; j < count; ++j) {
            const uint64_t value = reg(cpu, data[j]);
            for (size_t i = 0; i < size; ++i)
                bytes[j * size + i] = (uint8_t)(value >> (8 * i));
        }
        if (!write || write(context, address, bytes, length) != 1) return false;
    }
    if (mode & 1) {
        if (n == ZERO) cpu->sp = adjusted;
        else cpu->x[n] = adjusted;
    }
    return true;
}

static uint32_t compare_nzcv(uint64_t a, uint64_t b, uint64_t result, uint64_t sign)
{
    const bool overflow = ((a ^ b) & (a ^ result) & sign) != 0;
    return ((result & sign) ? 0x80000000u : 0u) |
           (result == 0 ? 0x40000000u : 0u) |
           (a >= b ? 0x20000000u : 0u) |
           (overflow ? 0x10000000u : 0u);
}

static void subtract_flags(mp_cpu *cpu, uint32_t w, enum opcode op)
{
    const unsigned d = w & 31, n = (w >> 5) & 31;
    const unsigned bits = (w >> 31) ? 64 : 32;
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    /* Only the immediate form treats Rn=31 as SP. Both discard Rd=31. */
    const uint64_t a = narrowed(op == SUB_FLAGS && n == ZERO ? cpu->sp : reg(cpu, n), w);
    uint64_t b;
    if (op == SUB_FLAGS_REG) {
        const unsigned shift = (w >> 10) & 63, kind = (w >> 22) & 3;
        const uint64_t rhs = narrowed(reg(cpu, (w >> 16) & 31), w);
        b = kind == 0 ? rhs << shift : rhs >> shift;
        /* ASR: fill only when shifting a negative operand by at least one bit. */
        if (kind == 2 && shift && (rhs & sign)) b |= UINT64_MAX << (bits - shift);
        b = narrowed(b, w);
    } else {
        const unsigned shift = (w & (1u << 22)) ? 12 : 0;
        b = (uint64_t)((w >> 10) & 4095) << shift;
    }
    const uint64_t result = narrowed(a - b, w);
    cpu->nzcv = compare_nzcv(a, b, result, sign);
    if (d != ZERO) cpu->x[d] = result; /* CMP discards the result, not SP. */
}

static bool condition_holds(uint32_t flags, unsigned cond)
{
    const bool n = (flags & 0x80000000u) != 0, z = (flags & 0x40000000u) != 0;
    const bool c = (flags & 0x20000000u) != 0, v = (flags & 0x10000000u) != 0;
    bool holds;
    switch (cond >> 1) {
    case 0: holds = z; break;           /* EQ / NE */
    case 1: holds = c; break;           /* CS / CC */
    case 2: holds = n; break;           /* MI / PL */
    case 3: holds = v; break;           /* VS / VC */
    case 4: holds = c && !z; break;     /* HI / LS */
    case 5: holds = n == v; break;      /* GE / LT */
    case 6: holds = !z && n == v; break; /* GT / LE */
    default: return true;               /* AL and NV are unconditional in A64. */
    }
    return (cond & 1) ? !holds : holds;
}

mp_cpu_stop mp_cpu_run_mapped(mp_cpu *cpu, size_t budget, mp_cpu_access fetch,
                              mp_cpu_access read, mp_cpu_access write,
                              void *context)
{
    return mp_cpu_run_mapped_with_backend(cpu, budget, fetch, read, write,
                                          context, NULL, NULL);
}

static bool fetch_word(mp_cpu_access fetch, void *context, uint64_t pc, uint8_t bytes[4])
{
    return !(pc & 3) && pc <= UINT64_MAX - 4 &&
           fetch(context, pc, bytes, 4) == 1;
}

mp_cpu_stop mp_cpu_run_mapped_with_backend(mp_cpu *cpu, size_t budget,
                                          mp_cpu_access fetch, mp_cpu_access read,
                                          mp_cpu_access write, void *context,
                                          mp_cpu_backend backend, void *backend_context)
{
    if (!cpu || !fetch) return MP_CPU_FAULT;
    while (budget) {
        uint8_t bytes[4] = {0};
        if (!fetch_word(fetch, context, cpu->pc, bytes)) return MP_CPU_FAULT;
        uint32_t w = read_word(bytes);
        enum opcode op = decode_mapped(w);
        if (backend && arithmetic(op)) {
            uint8_t block[BLOCK_LIMIT * 4];
            size_t count = 0;
            bool fault = false;
            do {
                memcpy(block + 4 * count, bytes, 4);
                ++count;
                if (count == BLOCK_LIMIT || count == budget) break;
                if (!fetch_word(fetch, context, cpu->pc + 4 * count, bytes)) {
                    fault = true;
                    break;
                }
                w = read_word(bytes);
                /* Only core arithmetic can extend this block. Avoid testing
                   every hot word against the mapped-only instruction set. */
                op = decode(w);
            } while (arithmetic(op));
            run_block(cpu, block, count, backend, backend_context);
            budget -= count;
            /* The prefix retires before any pending fault. A non-arithmetic
               boundary word is dispatched below without a second fetch. */
            if (fault) return MP_CPU_FAULT;
            if (arithmetic(op)) continue;
            if (op == UNKNOWN) op = decode_mapped(w);
        }
        const uint64_t pc = cpu->pc;
        uint64_t next = pc + 4;
        if (arithmetic(op)) {
            interpret(cpu, w, op);
        } else {
            switch (op) {
            case LOGICAL_IMM: {
                const uint64_t mask = logical_mask(w);
                if (!mask) return MP_CPU_UNSUPPORTED;
                /* Rn=31 reads ZR; Rd=31 instead writes SP/WSP. */
                const uint64_t src = reg(cpu, (w >> 5) & 31);
                const uint64_t value = narrowed((w & (1u << 29)) ? src | mask : src & mask, w);
                if ((w & 31) == ZERO) cpu->sp = value;
                else cpu->x[w & 31] = value;
                break;
            }
            case TST_IMM_W: {
                const uint64_t mask = logical_mask(w);
                if (!mask) return MP_CPU_UNSUPPORTED;
                /* Both WZR operands are zero/discard, neither denotes SP. */
                const uint32_t result = (uint32_t)(reg(cpu, (w >> 5) & 31) & mask);
                cpu->nzcv = (result & UINT32_C(0x80000000)) |
                            (result == 0 ? UINT32_C(0x40000000) : 0);
                break;
            }
            case READ_TPIDR:
                if ((w & 31) != ZERO) cpu->x[w & 31] = cpu->tpidr_el0;
                break;
            case READ_TPIDRRO:
                if ((w & 31) != ZERO) cpu->x[w & 31] = cpu->tpidrro_el0;
                break;
            case WRITE_TPIDR:
                cpu->tpidr_el0 = reg(cpu, w & 31);
                break;
            case PC_RELATIVE: {
                const unsigned d = w & 31;
                const uint32_t imm = (((w >> 5) & 0x7ffffu) << 2) | ((w >> 29) & 3);
                const uint64_t delta = sign_extend(imm, 21);
                /* ADRP always uses 4 KiB pages, independent of guest VM granularity. */
                if (d != ZERO) cpu->x[d] = (w >> 31)
                    ? (pc & ~UINT64_C(4095)) + (delta << 12) : pc + delta;
                break;
            }
            case LDR_LITERAL_W: {
                /* Use the current instruction address, not next PC. A literal
                 * is a data read even if it happens to be inside __TEXT. */
                const uint64_t delta = displacement((w >> 5) & 0x7ffffu, 19);
                const uint64_t address = pc + delta;
                uint8_t data[4] = {0};
                if (((delta >> 63) ? address > pc : address < pc) ||
                    address > UINT64_MAX - (sizeof(data) - 1) ||
                    !read || read(context, address, data, sizeof data) != 1)
                    return MP_CPU_FAULT;
                if ((w & 31) != ZERO) cpu->x[w & 31] = read_word(data);
                break;
            }
            case TRANSFER:
            case TRANSFER_PAIR:
            case TRANSFER_IMM9:
            case LDRB_REG:
                if (!transfer(cpu, w, op, read, write, context))
                    return MP_CPU_FAULT;
                break;
            case SUB_FLAGS:
            case SUB_FLAGS_REG:
                subtract_flags(cpu, w, op);
                break;
            case CCMP_REG_X:
                if (condition_holds(cpu->nzcv, (w >> 12) & 15)) {
                    const uint64_t a = reg(cpu, (w >> 5) & 31), b = reg(cpu, (w >> 16) & 31);
                    cpu->nzcv = compare_nzcv(a, b, a - b, UINT64_C(1) << 63);
                } else {
                    cpu->nzcv = (w & 15) << 28;
                }
                break;
            case SERVICE:
                cpu->pc = next;
                return MP_CPU_SVC;
            case RETURN:
            case BRANCH_REG:
            case CALL_REG:
                /* BLR X30 must read the old link before writing the new one. */
                next = reg(cpu, (w >> 5) & 31);
                if (op == RETURN && !next) return MP_CPU_EXIT;
                if (next & 3) return MP_CPU_FAULT;
                if (op == CALL_REG) cpu->x[30] = pc + 4;
                break;
            case CALL:
            case BRANCH:
            case COMPARE_BRANCH:
            case TEST_BRANCH:
            case COND_BRANCH: {
                uint64_t delta;
                if (op == TEST_BRANCH) {
                    /* Bits 31 and 23:19 select one bit of Xt. Rt=31 is ZR. */
                    const unsigned bit = ((w >> 31) << 5) | ((w >> 19) & 31);
                    const bool set = (reg(cpu, w & 31) >> bit) & 1;
                    if (set != ((w >> 24) & 1)) break;
                    delta = displacement((w >> 5) & 0x3fffu, 14);
                } else if (op == CALL || op == BRANCH) {
                    delta = displacement(w & 0x03ffffffu, 26);
                } else {
                    const bool take = op == COMPARE_BRANCH ? compare_branch_taken(cpu, w)
                                                            : condition_holds(cpu->nzcv, w & 15);
                    if (!take) break;
                    delta = displacement((w >> 5) & 0x7ffffu, 19);
                }
                next = pc + delta;
                /* A negative displacement is represented modulo 2^64. */
                if ((delta >> 63) ? next > pc : next < pc) return MP_CPU_FAULT;
                if (op == CALL) cpu->x[30] = pc + 4;
                break;
            }
            default:
                return MP_CPU_UNSUPPORTED;
            }
        }
        cpu->pc = next;
        --budget;
    }
    return MP_CPU_LIMIT;
}

/* AArch64 code generator. The generated leaf receives the register bank in X0.
   Every offset is a register slot, never a guest pointer. Only caller-saved
   X9/X10 are used as temporaries. No branch or trap is copied from the input. */
struct writer { uint8_t *out; size_t used; };

static void emit(struct writer *wr, uint32_t word)
{
    if (wr->out) {
        for (unsigned i = 0; i < 4; ++i)
            wr->out[wr->used + i] = (uint8_t)(word >> (8 * i));
    }
    wr->used += 4;
}

static void load_slot(struct writer *wr, unsigned dst, unsigned slot,
                      bool use_sp, bool wide)
{
    if (slot == ZERO && !use_sp)
        emit(wr, 0xd2800000u | dst); /* movz xD, #0 */
    else if (wide)
        emit(wr, 0xf9400000u | (slot << 10) | dst); /* ldr xD, [x0, #slot*8] */
    else
        emit(wr, 0xb9400000u | (slot << 11) | dst); /* ldr wD, [x0, #slot*8] */
}

static size_t translate(const uint8_t *text, size_t size, uint8_t *out)
{
    struct writer wr = {out, 0};
    emit(&wr, 0xd503245fu); /* bti c (hint on pre-BTI CPUs) */
    for (size_t off = 0; off < size; off += 4) {
        uint32_t w = read_word(text + off);
        enum opcode op = decode(w);
        unsigned d = w & 31, n = (w >> 5) & 31, m = (w >> 16) & 31;
        if (!arithmetic(op)) return 0;
        if (op == NOP || (d == ZERO && op != ARITH_IMM && op != ARITH_UXTW)) continue;
        if (op == MOVE_WIDE) {
            if (((w >> 29) & 3) == 3) load_slot(&wr, TEMP, d, false, true);
            emit(&wr, (w & ~31u) | TEMP);
        } else if (op == MOVE_REG) {
            load_slot(&wr, TEMP, m, false, (w >> 31) != 0);
        } else if (op == ARITH_IMM || op == UBFM) {
            /* UBFM uses ZR, not SP. Preserve the validated immediate
               fields, but rewrite both guest registers to a scratch slot. */
            load_slot(&wr, TEMP, n, op == ARITH_IMM, true);
            emit(&wr, (w & ~1023u) | (TEMP << 5) | TEMP);
        } else if (op == ARITH_REG || op == ARITH_UXTW || op == LOGICAL_REG || op == MUL) {
            /* Preserve only validated operation/shift fields. Even an
               extended operand with SP uses a register-bank load, not host SP. */
            load_slot(&wr, TEMP, n, op == ARITH_UXTW, true);
            load_slot(&wr, RHS, m, false, true);
            emit(&wr, (w & ~0x001f03ffu) | (RHS << 16) | (TEMP << 5) | TEMP);
        } else {
            return 0;
        }
        emit(&wr, 0xf9000000u | (d << 10) | TEMP); /* str x9, [x0, #d*8] */
    }
    emit(&wr, 0xd65f03c0u); /* ret */
    return wr.used;
}

size_t mp_cpu_emit_arm64(const uint8_t *text, size_t size, uint8_t *output,
                         size_t capacity)
{
    if (!text || !size || size > BLOCK_LIMIT * 4 || (size & 3)) return 0;
    size_t bytes = translate(text, size, NULL);
    if (!output) return bytes;
    if (!bytes || bytes > capacity) return 0;
    return translate(text, size, output);
}
