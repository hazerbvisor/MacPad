#include "mp_cpu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEXT UINT64_C(0x100000200)
#define DATA UINT64_C(0x200000000)
#define RET 0xd65f03c0u
#define WORDS(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
    const uint32_t *words;
    size_t count;
    uint64_t text;
    uint8_t data[64];
    size_t writable;
    unsigned fetches, reads, writes;
} memory;

static memory fixture(const uint32_t *words, size_t count)
{
    return (memory){.words = words, .count = count, .text = TEXT, .writable = 64};
}

static int fetch(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    memory *m = ctx;
    ++m->fetches;
    assert(length == 4 && !(address & 3));
    if (address < m->text || (address - m->text) / 4 >= m->count) return 0;
    const uint32_t w = m->words[(address - m->text) / 4];
    for (size_t i = 0; i < length; ++i) bytes[i] = (uint8_t)(w >> (8 * i));
    return 1;
}

static int load(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    memory *m = ctx;
    ++m->reads;
    if (address < DATA || address - DATA >= sizeof m->data ||
        length > sizeof m->data - (address - DATA)) {
        bytes[0] = 42; /* No scratch bytes may leak into guest registers. */
        return -1;
    }
    memcpy(bytes, m->data + (address - DATA), length);
    return 1;
}

static int store(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    memory *m = ctx;
    ++m->writes;
    if (address < DATA || address - DATA >= m->writable ||
        length > m->writable - (address - DATA)) return 0;
    memcpy(m->data + (address - DATA), bytes, length);
    return 1;
}

static mp_cpu_stop run(mp_cpu *cpu, memory *m, size_t budget)
{
    return mp_cpu_run_mapped(cpu, budget, fetch, load, store, m);
}

static void check_nested(void)
{
    const uint32_t program[] = {
        0xf90007fe, /* str x30, [sp, #8] */
        0x94000003, /* bl outer */
        0xf94007fe, /* ldr x30, [sp, #8] */
        RET,
        0xf9000bfe, /* outer: str x30, [sp, #16] */
        0x94000003, /* bl inner */
        0xf9400bfe, /* ldr x30, [sp, #16] */
        RET,
        0xb94003e0, /* inner: ldr w0, [sp] */
        0x11000400, /* add w0, w0, #1 */
        0xb90003e0, /* str w0, [sp] */
        RET
    };
    memory a = fixture(program, WORDS(program)), b = a;
    mp_cpu one = {.pc = TEXT, .sp = DATA}, two = one;
    a.data[0] = 17;
    b.data[0] = 42;
    assert(run(&one, &a, 0) == MP_CPU_LIMIT && a.fetches == 0);
    assert(run(&one, &a, 5) == MP_CPU_LIMIT);
    assert(one.pc == TEXT + 36 && one.x[0] == 17 && one.x[30] == TEXT + 24);
    assert(run(&two, &b, 12) == MP_CPU_EXIT && b.data[0] == 43);
    assert(a.data[0] == 17 && one.x[0] == 17);
    assert(run(&one, &a, 7) == MP_CPU_EXIT && a.data[0] == 18);
    assert(one.pc == TEXT + 12 && one.x[30] == 0 && two.x[30] == 0);
    assert(a.fetches == 12 && a.reads == 3 && a.writes == 3);
}

static void check_widths(void)
{
    const uint32_t program[] = {
        0x39000c81, 0x39400c82, /* strb w1, [x4,#3]; ldrb w2, [x4,#3] */
        0x79000c81, 0x79400c83, /* strh w1, [x4,#6]; ldrh w3, [x4,#6] */
        0xb9000c81, 0xb9400c85, /* str w1, [x4,#12]; ldr w5, [x4,#12] */
        0xf9000c81, 0xf9400c86, /* str x1, [x4,#24]; ldr x6, [x4,#24] */
        0xf90013ff, 0xf94013ff, /* str xzr,[sp,#32]; ldr xzr,[sp,#32] */
        RET
    };
    memory m = fixture(program, WORDS(program));
    memset(m.data, 0xcc, sizeof m.data);
    mp_cpu c = {.pc = TEXT, .sp = DATA};
    c.x[1] = UINT64_C(0x1122334455667788);
    c.x[2] = c.x[3] = c.x[5] = UINT64_MAX;
    c.x[4] = DATA + 1; /* Unaligned data through an ordinary base register. */
    assert(run(&c, &m, 8) == MP_CPU_LIMIT);
    assert(c.x[2] == 0x88 && c.x[3] == 0x7788 && c.x[5] == 0x55667788);
    assert(c.x[6] == c.x[1] && m.data[4] == 0x88 && m.data[7] == 0x88);
    assert(m.data[13] == 0x88 && m.data[25] == 0x88 && m.data[32] == 0x11);
    assert(m.data[6] == 0xcc && m.data[9] == 0xcc && m.data[33] == 0xcc);
    assert(run(&c, &m, 3) == MP_CPU_EXIT && c.sp == DATA);
    for (size_t i = 32; i < 40; ++i) assert(!m.data[i]);
    assert(m.reads == 5 && m.writes == 5);
}

static void check_ldrb_register(void)
{
    /* ARM64 register-indexed unsigned byte reads. Test all eight option
       fields with both S values, aliases, SP, LR, ZR and all GPR indices. */
    for (unsigned ext = 0; ext < 8; ++ext) {
        for (unsigned scale = 0; scale < 2; ++scale) {
            for (unsigned rt = 0; rt < 32; ++rt) {
                for (unsigned rn = 0; rn < 32; ++rn) {
                    for (unsigned rm = 0; rm < 32; ++rm) {
                        const uint32_t w = 0x38600800u | (rm << 16) | (ext << 13)
                                         | (scale << 12) | (rn << 5) | rt;
                        mp_cpu c = {.pc = TEXT, .sp = DATA+32, .nzcv = 0xa0000000};
                        if (rt != 31) c.x[rt] = UINT64_MAX;
                        if (rn != 31) c.x[rn] = c.sp;
                        size_t off = 32;
                        if (rm != 31 && rm == rn) {
                            /* The same value supplies both operands. */
                            c.x[rm] = (ext & 1 ? DATA/2 : DATA) + 8;
                            off = 16;
                        } else if (rm != 31) {
                            c.x[rm] = ext & 4 ? UINT64_MAX-2 : 3;
                            if (!(ext & 1)) c.x[rm] ^= UINT64_C(0xcafebabe00000000);
                            off = ext & 4 ? 29 : 35;
                        }
                        const int valid = (ext & 2) != 0;
                        memory m = fixture(&w, 1);
                        m.data[off] = 0xf3;
                        mp_cpu expected = c;
                        if (valid) {
                            expected.pc += 4;
                            if (rt != 31) expected.x[rt] = 0xf3;
                        }
                        assert(run(&c, &m, 1) == (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                        assert(m.reads == (unsigned)valid && !m.writes && m.fetches == 1);
                        assert(c.pc == expected.pc && c.sp == expected.sp &&
                               c.nzcv == expected.nzcv && !memcmp(c.x, expected.x, sizeof c.x));
                    }
                }
            }
        }
    }

    /* First form is emitted by the original retained-cache guest. */
    static const struct {
        uint32_t w;
        uint64_t base, index;
        unsigned reads;
    } faults[] = {
        {0x3869694b, DATA, 64, 1},             /* outside the view */
        {0x3869694b, DATA, UINT64_MAX, 0},     /* LSL cannot wrap */
        {0x3869494b, UINT64_MAX, 1, 0},       /* UXTW overflow */
        {0x3869c94b, 1, 0xfffffffeu, 0},       /* SXTW underflow */
        {0x3869e94b, 1, UINT64_MAX-1, 0},     /* SXTX underflow */
        {0x3869e94b, UINT64_MAX, 1, 0},       /* SXTX overflow */
        {0x38696beb, DATA+1, 1, 0},           /* misaligned SP */
        {0x3869695f, DATA, 64, 1}             /* ZR must not suppress a fault */
    };
    for (size_t i=0; i<WORDS(faults); ++i) {
        memory m = fixture(&faults[i].w, 1);
        mp_cpu c = {.pc = TEXT, .sp = faults[i].base};
        c.x[9] = faults[i].index;
        c.x[10] = faults[i].base;
        c.x[11] = 77;
        const mp_cpu before = c;
        assert(run(&c, &m, 1) == MP_CPU_FAULT && m.reads == faults[i].reads && !m.writes);
        assert(c.pc == before.pc && c.sp == before.sp && !memcmp(c.x, before.x, sizeof c.x));
    }
    const uint32_t others[] = {
        0x3829694b, 0x38a9694b, 0x38e9694b, /* STRB, LDRSB X/W */
        0x7869694b, 0xb869694b, 0xf869694b, /* LDRH, LDR W/X */
        0x3c69694b, 0x3869614b              /* SIMD and different addressing mode */
    };
    for (size_t i=0; i<WORDS(others); ++i) {
        memory m = fixture(others+i, 1);
        mp_cpu c = {.pc = TEXT};
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT && !m.reads && !m.writes);
    }
    const uint8_t legacy[] = {0x4b, 0x69, 0x69, 0x38};
    mp_cpu c = {.pc = TEXT};
    assert(mp_cpu_run(&c, legacy, sizeof legacy, TEXT, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT);
}

static void check_imm9(void)
{
    /* Every signed displacement, access width, direction and mode. Hold
       the effective address fixed to catch incorrectly scaled offsets. */
    const uint64_t address = DATA + 17, value = UINT64_C(0x8123456789abcdef);
    for (unsigned scale = 0; scale < 4; ++scale) {
        const unsigned width = 1u << scale;
        const uint64_t mask = UINT64_MAX >> ((8 - width) * 8);
        for (unsigned mode = 0; mode < 4; ++mode) {
            for (int delta = -256; delta < 256; ++delta) {
                const uint64_t base = mode == 1 ? address : address - delta;
                for (unsigned load_bit = 0; load_bit < 2; ++load_bit) {
                    const uint32_t w = 0x38000081u | ((uint32_t)scale << 30) | (load_bit << 22)
                                     | (((uint32_t)delta & 511) << 12) | (mode << 10);
                    memory m = fixture(&w, 1);
                    memset(m.data, 0xa5, sizeof m.data);
                    for (unsigned i = 0; i < 8; ++i) m.data[17 + i] = (uint8_t)(0x80 + i);
                    uint8_t expected[sizeof m.data];
                    memcpy(expected, m.data, sizeof expected);
                    mp_cpu c = {.pc = TEXT, .nzcv = 0x90000000, .sp = DATA + 64};
                    c.x[4] = base;
                    c.x[1] = value;
                    const int valid = mode != 2;
                    assert(run(&c, &m, 1) == (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                    assert(c.pc == TEXT + (valid ? 4 : 0) && c.nzcv == 0x90000000);
                    assert(c.x[4] == ((mode & 1) ? base + delta : base));
                    assert(m.reads == (valid && load_bit) && m.writes == (valid && !load_bit));
                    assert(c.x[1] == (m.reads ? UINT64_C(0x8786858483828180) & mask : value));
                    if (m.writes)
                        for (unsigned i = 0; i < width; ++i)
                            expected[17 + i] = (uint8_t)(value >> (8 * i));
                    assert(!memcmp(m.data, expected, sizeof expected));
                }
            }
        }
    }

    const uint32_t code[] = {
        0xf81f0ffe, 0xf84107fe, /* str x30,[sp,#-16]!; ldr x30,[sp],#16 */
        0xf85f0fff, 0xf80107ff, /* ldr xzr,[sp,#-16]!; str xzr,[sp],#16 */
        0xf8000084, 0xf8400084  /* stur x4,[x4]; ldur x4,[x4] (no writeback) */
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .sp = DATA + 64};
    c.x[30] = value;
    c.x[4] = DATA;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == DATA + 48 && m.data[48] == 0xef);
    c.x[30] = 0;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == DATA + 64 && c.x[30] == value);
    assert(run(&c, &m, 2) == MP_CPU_LIMIT && c.sp == DATA + 64 && !m.data[48]);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[4] == DATA && m.data[4] == 2);
    m.data[0] = 42;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[4] == DATA + 42);
}

static void check_imm9_faults(void)
{
    const uint32_t code[] = {
        0xf81f0ffe, 0xf84107fe, /* str x30,[sp,#-16]!; ldr x30,[sp],#16 */
        0xf8008481, 0xf85f8c82, /* str x1,[x4],#8; ldr x2,[x4,#-8]! */
        0xf8400084,             /* ldur x4,[x4] */
        0xf8008484, 0xf85f8c84, /* constrained writeback overlaps */
        0xb8800082, 0x78800082, /* LDURSW, LDURSH */
        0xf8800080, 0x3cc00082, /* PRFUM, SIMD */
        0xf8656882, 0xb8210082  /* register offset, atomic */
    };
    memory m = fixture(code, WORDS(code));
    m.writable = 55;
    mp_cpu c = {.pc = TEXT, .sp = DATA + 64};
    c.x[30] = UINT64_MAX;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT && c.sp == DATA + 64);
    for (size_t i = 0; i < sizeof m.data; ++i) assert(!m.data[i]);
    c.sp -= 8; /* Misaligned SP, even if the span fits. */
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.sp == DATA + 56);
    c.sp = DATA + 64;
    c.pc += 4;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 4 && c.sp == DATA + 64);
    assert(c.x[30] == UINT64_MAX && m.writes == 1 && m.reads == 1);
    c.pc += 4;
    c.x[4] = UINT64_MAX - 7; /* Post-index writeback would wrap. */
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.x[4] == UINT64_MAX - 7);
    c.pc += 4;
    c.x[4] = 4;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.x[4] == 4);
    c.pc += 4;
    c.x[4] = UINT64_MAX - 6;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.x[4] == UINT64_MAX - 6);
    c.x[4] = DATA + 8;
    for (size_t i = 5; i < WORDS(code); ++i) {
        c.pc = TEXT + i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + i * 4);
        assert(c.x[4] == DATA + 8);
    }
    assert(m.writes == 1 && m.reads == 1);
}

static void check_flags(void)
{
    const uint32_t loop[] = {
        0xf1000400, /* subs x0, x0, #1 */
        0x54ffffe1, /* b.ne -4 */
        0xd4001001, /* svc #0x80 */
        0x54000040, /* b.eq +8 */
        0,
        0x714007ff, /* cmp wsp, #1, lsl #12 */
        0x71000421, /* subs w1, w1, #1 */
        0xf100045f, /* cmp x2, #1 */
        RET
    };
    memory m = fixture(loop, WORDS(loop));
    mp_cpu c = {.pc = TEXT, .sp = DATA + 4096};
    c.x[0] = 2;
    c.x[1] = UINT64_C(0xffffffff80000000);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.nzcv == 0x20000000);
    assert(run(&c, &m, 4) == MP_CPU_SVC && c.nzcv == 0x60000000);
    assert(c.x[0] == 0 && c.pc == TEXT + 12);
    assert(run(&c, &m, 2) == MP_CPU_LIMIT && c.nzcv == 0x60000000);
    assert(c.sp == DATA + 4096 && c.pc == TEXT + 24);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.nzcv == 0x30000000);
    assert(c.x[1] == 0x7fffffff);
    assert(run(&c, &m, 2) == MP_CPU_EXIT && c.nzcv == 0x80000000);
    for (unsigned cond = 0; cond < 16; ++cond) {
        const uint32_t branch = 0x54000040u | cond; /* b.cond +8 */
        m = fixture(&branch, 1);
        for (unsigned f = 0; f < 2; ++f) {
            const unsigned taken = f ? 0xe655 : 0xd6aa;
            c = (mp_cpu){.pc = TEXT, .nzcv = f ? 0xf0000000u : 0};
            assert(run(&c, &m, 1) == MP_CPU_LIMIT);
            assert(c.pc == TEXT + ((taken & (1u << cond)) ? 8 : 4));
        }
    }
}

static void check_register_flags(void)
{
    /* Independent oracle: shift one bit at a time, and use signed comparison
       (N != V) after flipping the sign bit to predict overflow. */
    const uint64_t values[] = {0, 1, UINT64_MAX, 0x7fffffff, 0x80000000,
        UINT64_C(0x7fffffffffffffff), UINT64_C(0x8000000000000000),
        UINT64_C(0x800000017fffffff), UINT64_C(0x7fffffff80000001)};
    for (unsigned wide = 0; wide < 2; ++wide) {
        const unsigned bits = wide ? 64 : 32;
        const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
        const uint64_t sign = UINT64_C(1) << (bits - 1);
        for (unsigned kind = 0; kind < 4; ++kind) {
            for (unsigned shift = 0; shift < 64; ++shift) {
                const uint32_t op = 0x6b010000u | (wide << 31) | (kind << 22) | (shift << 10);
                const int valid = kind != 3 && shift < bits;
                for (size_t i = 0; i < WORDS(values); ++i) {
                    for (size_t j = 0; j < WORDS(values); ++j) {
                        const uint64_t a = values[i] & mask;
                        uint64_t b = values[j] & mask;
                        for (unsigned s = 0; s < shift; ++s) {
                            if (kind == 0) b = (b << 1) & mask;
                            else b = (b >> 1) | (kind == 2 ? b & sign : 0);
                        }
                        const uint64_t result = (a - b) & mask;
                        const int neg = (result & sign) != 0;
                        const uint32_t flags = ((uint32_t)neg << 31) |
                            ((uint32_t)(a == b) << 30) | ((uint32_t)(a >= b) << 29) |
                            ((uint32_t)(neg != ((a ^ sign) < (b ^ sign))) << 28);
                        /* Rd aliases Rn or Rm, or discards the result (CMP). */
                        const unsigned dest[] = {0, 1, 31};
                        for (size_t k = 0; k < WORDS(dest); ++k) {
                            const uint32_t word = op | dest[k];
                            memory m = fixture(&word, 1);
                            mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0x90000000,
                                        .x = {values[i], values[j]}};
                            assert(run(&c, &m, 1) == (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                            assert(c.pc == TEXT + (valid ? 4 : 0) && c.sp == DATA);
                            assert(c.nzcv == (valid ? flags : 0x90000000u));
                            assert(c.x[0] == (valid && dest[k] == 0 ? result : values[i]));
                            assert(c.x[1] == (valid && dest[k] == 1 ? result : values[j]));
                            assert(m.fetches == 1 && !m.reads && !m.writes);
                        }
                    }
                }
            }
        }
    }
    const uint32_t code[] = {
        0xeb0103e2, /* subs x2,xzr,x1 */
        0x6b1f005f, /* cmp w2,wzr */
        0xeb1f03ff, /* cmp xzr,xzr */
        0xeb21601f  /* extended register: cmp x0,x1,uxtx (unsupported) */
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .sp = DATA, .x = {0, 1}};
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[2] == UINT64_MAX && c.nzcv == 0x80000000u);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.nzcv == 0xa0000000u);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.nzcv == 0x60000000u);
    assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + 12 && c.sp == DATA);
}

static void check_ccmp_register_x(void)
{
    /* For each condition, bit i means that condition is true for NZCV=i. */
    const uint16_t truth[] = {
        0xf0f0, 0x0f0f, 0xcccc, 0x3333, 0xff00, 0x00ff, 0xaaaa, 0x5555,
        0x0c0c, 0xf3f3, 0xaa55, 0x55aa, 0x0a05, 0xf5fa, 0xffff, 0xffff
    };
    const struct { uint64_t a, b; unsigned flags; } cases[] = {
        {0, 1, 8}, {0, 0, 6}, {2, 1, 2}, {UINT64_MAX, 1, 10},
        {UINT64_C(0x8000000000000000), 1, 3},
        {UINT64_C(0x7fffffffffffffff), UINT64_MAX, 9},
    };
    for (unsigned cond = 0; cond < WORDS(truth); ++cond)
        for (unsigned flags = 0; flags < 16; ++flags)
            for (size_t i = 0; i < WORDS(cases); ++i)
                for (unsigned fallback = 0; fallback < 16; ++fallback) {
                    const uint32_t word = 0xfa570340u | (cond << 12) | fallback;
                    memory m = fixture(&word, 1);
                    mp_cpu c = {.pc = TEXT, .sp = DATA + 3, .nzcv = flags << 28,
                                .tpidr_el0 = 0x12345678, .tpidrro_el0 = 0x9abcdef0};
                    for (unsigned j = 0; j < 31; ++j) c.x[j] = UINT64_MAX - j;
                    c.x[26] = cases[i].a;
                    c.x[23] = cases[i].b;
                    const uint32_t nzcv = ((truth[cond] >> flags) & 1) ? cases[i].flags : fallback;
                    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4);
                    assert(c.nzcv == nzcv << 28 && c.sp == DATA + 3 &&
                           c.tpidr_el0 == 0x12345678 && c.tpidrro_el0 == 0x9abcdef0);
                    for (unsigned j = 0; j < 31; ++j)
                        assert(c.x[j] == (j == 26 ? cases[i].a : j == 23 ? cases[i].b : UINT64_MAX - j));
                    assert(m.fetches == 1 && !m.reads && !m.writes);
                }
    const uint32_t code[] = {
        0xfa5fe3e9, /* ccmp xzr,xzr,#9,al: Z+C, never SP */
        0x7a579340, /* W CCMP (register) */
        0xfa579b40, /* X CCMP (immediate) */
        0xba579340, /* X CCMN (register) */
        0xfa579350, /* reserved bit 4 */
        0xfa579740  /* reserved bit 10 */
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .sp = DATA + 3, .nzcv = 0xa0000000};
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4 && c.nzcv == 0x60000000u);
    for (size_t i = 1; i < WORDS(code); ++i) {
        c.pc = TEXT + i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + i * 4 &&
               c.nzcv == 0x60000000u);
    }
    assert(c.sp == DATA + 3 && !m.reads && !m.writes);
}

static void check_logical_masks(void)
{
    /* Build an independent oracle by enumerating runs, not decoding fields.
       Include noncanonical rotations and all reserved N:immr:imms values. */
    for (unsigned wide = 0; wide < 2; ++wide) {
        uint64_t expected[8192] = {0};
        const unsigned bits = wide ? 64 : 32;
        for (unsigned size = 2; size <= bits; size *= 2) {
            for (unsigned ones = 1; ones < size; ++ones) {
                const unsigned imms = ((0u - 2 * size) & 63) | (ones - 1);
                for (unsigned r = 0; r < 64; ++r) {
                    const unsigned idx = (size == 64 ? 4096 : 0) | (r << 6) | imms;
                    assert(!expected[idx]);
                    for (unsigned bit = 0; bit < bits; ++bit)
                        if ((bit + r) % size < ones) expected[idx] |= UINT64_C(1) << bit;
                }
            }
        }
        unsigned valid = 0;
        for (unsigned i = 0; i < WORDS(expected); ++i) {
            const uint32_t word = 0x12000001u | ((uint32_t)wide << 31) | (i << 10);
            memory m = fixture(&word, 1);
            mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0x90000000, .x = {UINT64_MAX, 77}};
            if (expected[i]) {
                ++valid;
                assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4);
                assert(c.x[1] == expected[i]);
            } else {
                assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT);
                assert(c.x[1] == 77);
            }
            assert(c.sp == DATA && c.x[0] == UINT64_MAX && c.nzcv == 0x90000000);
            assert(m.fetches == 1 && !m.reads && !m.writes);

            /* The same mask oracle checks every ORR encoding, including
               fields the architecture reserves and W zero extension. */
            const uint32_t orr = word | (1u << 29);
            m = fixture(&orr, 1);
            c.pc = TEXT;
            c.x[0] = UINT64_C(0xfedcba9876543210);
            c.x[1] = 77;
            assert(run(&c, &m, 1) == (expected[i] ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
            const uint64_t value = (c.x[0] | expected[i]) & (wide ? UINT64_MAX : UINT32_MAX);
            assert(c.x[1] == (expected[i] ? value : 77) && c.pc == TEXT + (expected[i] ? 4 : 0));
            assert(c.sp == DATA && c.x[0] == UINT64_C(0xfedcba9876543210) && c.nzcv == 0x90000000);
            assert(m.fetches == 1 && !m.reads && !m.writes);

            /* W TST reuses only the mask oracle. Nonzero incoming C/V,
               high halves, negative, nonzero-positive and zero results. */
            if (!wide) {
                const uint64_t operands[] = {
                    UINT64_C(0xabcdef1200000000), UINT64_MAX, UINT64_C(0xbeef89ab80000001)
                };
                const uint32_t tst = (word & ~31u) | 0x6000001fu;
                for (size_t j = 0; j < WORDS(operands); ++j) {
                    m = fixture(&tst, 1);
                    c = (mp_cpu){.pc = TEXT, .sp = DATA + 3, .nzcv = 0xf0000000,
                                 .x = {operands[j], 77}};
                    c.tpidr_el0 = UINT64_C(0xdeadbeef);
                    c.tpidrro_el0 = UINT64_C(0x12345678);
                    const uint32_t anded = (uint32_t)(operands[j] & expected[i]);
                    const uint32_t flags = !anded ? 0x40000000u : anded & 0x80000000u;
                    assert(run(&c, &m, 1) == (expected[i] ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                    assert(c.pc == TEXT + (expected[i] ? 4 : 0) &&
                           c.nzcv == (expected[i] ? flags : 0xf0000000u));
                    assert(c.sp == DATA + 3 && c.x[0] == operands[j] && c.x[1] == 77 &&
                           c.tpidr_el0 == UINT64_C(0xdeadbeef) &&
                           c.tpidrro_el0 == UINT64_C(0x12345678));
                    assert(m.fetches == 1 && !m.reads && !m.writes);
                }
            }
        }
        assert(valid == (wide ? 7680 : 3648));
    }
    const uint32_t program[] = {
        0x927cec1f, /* and sp,x0,#-16 */
        0x121c6c1f, /* and wsp,w0,#-16 */
        0x924107e2, /* and x2,xzr,#0x8000000000000001 */
        0x9204cc00, /* and x0,x0,#0xf0f0f0f0f0f0f0f0 */
        0x1240001f, /* W with N=1 */
        0x927ffc1f, /* reserved all-one mask */
        0xf240001f, /* tst x0,#1 (flag-setting) */
        0xd2401c01  /* eor x1,x0,#0xff */
    };
    memory m = fixture(program, WORDS(program));
    mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0x50000000};
    c.x[0] = UINT64_C(0xfedcba987654321f);
    c.x[2] = UINT64_MAX;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == UINT64_C(0xfedcba9876543210));
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == 0x76543210);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && !c.x[2]);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[0] == UINT64_C(0xf0d0b09070503010));
    for (size_t i = 4; i < WORDS(program); ++i) {
        c.pc = TEXT + i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + i * 4);
        assert(c.sp == 0x76543210 && c.nzcv == 0x50000000);
    }
}

static void check_tst_alias(void)
{
    const uint32_t code[] = {
        0x7200051f, /* tst w8,#3, actual source-reference alignment check */
        0x720007ff, /* tst wzr,#3: must not consult SP */
        0x72000501, /* ands w1,w8,#3: writing form, not included */
        0xf240001f, /* tst x0,#1: not included */
        0x6a00001f, /* tst w0,w0: register form, not included */
        0x7240051f  /* reserved: N=1 on W form */
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .sp = DATA + 3, .nzcv = 0xf0000000};
    c.x[8] = UINT64_C(0x8123456700000002);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4 && !c.nzcv);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 8 && c.nzcv == 0x40000000u);
    for (size_t i = 2; i < WORDS(code); ++i) {
        c.pc = TEXT + i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + i * 4 &&
               c.nzcv == 0x40000000u);
    }
    assert(c.sp == DATA + 3 && c.x[8] == UINT64_C(0x8123456700000002) &&
           !c.x[1] && !m.reads && !m.writes);
}

static void check_or_immediate(void)
{
    const uint32_t code[] = {
        0xb2401c1f, /* orr sp,x0,#0xff */
        0x3200001f, /* orr wsp,w0,#1 */
        0xb204cfe2, /* orr x2,xzr,#0xf0f0f0f0f0f0f0f0 */
        0xb2410400  /* orr x0,x0,#0x8000000000000001 */
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0x50000000, .x = {UINT64_C(0x1234567812345600)}};
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == UINT64_C(0x12345678123456ff));
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.sp == 0x12345601);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[2] == UINT64_C(0xf0f0f0f0f0f0f0f0));
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[0] == UINT64_C(0x9234567812345601));
    assert(c.nzcv == 0x50000000 && c.sp == 0x12345601 && !m.reads && !m.writes);
}

static void check_bit_branches(void)
{
    /* Set only the target bit or its complement. Neither outcome should
       depend on the other bits, NZCV, LR or SP. */
    for (unsigned bit = 0; bit < 64; ++bit) {
        for (unsigned sense = 0; sense < 2; ++sense) {
            const uint32_t word = 0x36000043u | ((uint32_t)(bit >> 5) << 31)
                                | (sense << 24) | ((bit & 31) << 19); /* Rt=3, +8 */
            for (unsigned set = 0; set < 2; ++set) {
                memory m = fixture(&word, 1);
                const uint64_t mask = UINT64_C(1) << bit;
                mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0xf0000000};
                c.x[3] = set ? mask : ~mask;
                c.x[30] = 23;
                assert(run(&c, &m, 1) == MP_CPU_LIMIT);
                assert(c.pc == TEXT + (set == sense ? 8 : 4));
                assert(c.x[3] == (set ? mask : ~mask) && c.x[30] == 23);
                assert(c.sp == DATA && c.nzcv == 0xf0000000);
                assert(m.fetches == 1 && !m.reads && !m.writes);
            }
        }
    }

    for (int delta = -32768; delta <= 32764; delta += 4) {
        const uint32_t word = 0x3600001fu | (((uint32_t)(delta / 4) & 0x3fff) << 5);
        memory m = fixture(&word, 1);
        mp_cpu c = {.pc = TEXT};
        assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + delta && m.fetches == 1);
    }

    const uint32_t program[] = {
        0xb6fbffff, /* tbz xzr,#63,+32764 */
        0xb7fc0000, /* tbnz x0,#63,-32768 */
        0x37f4001f, /* tbnz wzr,#30,-32768 */
        0xb7000000  /* tbnz x0,#32,+0 */
    };
    memory m = fixture(program, WORDS(program));
    mp_cpu c = {.pc = TEXT, .sp = UINT64_MAX};
    c.x[0] = UINT64_MAX;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 32764 && m.fetches == 1);
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 32764 && m.fetches == 2);
    c.pc = TEXT + 4;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4 - 32768);
    c.pc = TEXT + 8;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 12);
    assert(run(&c, &m, 20) == MP_CPU_LIMIT && c.pc == TEXT + 12 && m.fetches == 24);
    m.text = c.pc = UINT64_MAX - 7;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == m.text);
    m.text = 0;
    c.pc = 4;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == 4);
    c.x[0] = 0; /* The untaken edge would wrap. Do not evaluate it. */
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == 8);
    assert(c.sp == UINT64_MAX && !m.reads && !m.writes);
}

/* LLVM AArch64 instruction words, including signed immediate endpoints. */
static void check_addressing(void)
{
    const uint32_t program[] = {
        0x70000000, 0x70ffffa1, /* adr x0,#3; adr x1,#-9 */
        0x707fffe2, 0x10800003, /* adr x2,#1048575; adr x3,#-1048576 */
        0x3000001f,             /* adr xzr,#1 */
        0xf0000004, 0xf0ffffe5, /* adrp x4,#12288; adrp x5,#-4096 */
        0xf07fffe6, 0x90800007, /* adrp x6,#4294963200; adrp x7,#-4294967296 */
        0xf0ffffff, RET         /* adrp xzr,#-4096; ret */
    };
    memory m = fixture(program, WORDS(program));
    m.text = TEXT + 0x1de8; /* The two ADRPs below straddle a 4 KiB boundary. */
    const uint64_t page = m.text & ~UINT64_C(4095);
    mp_cpu c = {.pc = m.text, .sp = DATA, .nzcv = 0xa0000000};
    assert(run(&c, &m, WORDS(program)) == MP_CPU_EXIT);
    assert(c.x[0] == m.text + 3 && c.x[1] == m.text - 5);
    assert(c.x[2] == m.text + 8 + 1048575 && c.x[3] == m.text + 12 - 1048576);
    assert(c.x[4] == page + 12288 && c.x[5] == page);
    assert(c.x[6] == page + UINT64_C(0x100000000));
    assert(c.x[7] == page + 4096 - UINT64_C(0x100000000));
    assert(c.sp == DATA && c.nzcv == 0xa0000000 && !m.reads && !m.writes);

    /* Address formation can wrap without ever accessing host memory. */
    m.text = c.pc = 0;
    assert(run(&c, &m, WORDS(program)) == MP_CPU_EXIT);
    assert(c.x[1] == UINT64_MAX - 4 && c.x[5] == UINT64_MAX - 4095);
    m.text = c.pc = UINT64_MAX - 255;
    assert(run(&c, &m, WORDS(program)) == MP_CPU_EXIT);
    assert(c.x[2] == 1048575 - 248 && c.x[4] == 8192);
}

static void check_indirect(void)
{
    const uint32_t stub[] = {
        0xb0000010,  /* adrp x16,#4096 */
        0xf9400610,  /* ldr x16,[x16,#8] */
        0xd61f0200,  /* br x16 */
        0, RET
    };
    memory m = fixture(stub, WORDS(stub));
    m.text = DATA - 0x900;
    for (size_t i = 0; i < 8; ++i) m.data[8 + i] = (uint8_t)((m.text + 16) >> (8 * i));
    mp_cpu c = {.pc = m.text};
    assert(run(&c, &m, 3) == MP_CPU_LIMIT);
    assert(c.pc == m.text + 16 && !c.x[30] && m.reads == 1);
    assert(run(&c, &m, 1) == MP_CPU_EXIT);

    const uint32_t calls[] = {
        0x10000070,  /* adr x16,#12 */
        0xd63f0200,  /* blr x16 */
        0xd61f0220,  /* br x17 */
        RET,
        0xd63f03c0,  /* blr x30 */
        0xd61f03e0,  /* br xzr */
        0xd63f03e0,  /* blr xzr */
        0xd61f0a1f,  /* braaz x16 (unsupported) */
        0xd63f0a1f   /* blraaz x16 (unsupported) */
    };
    m = fixture(calls, WORDS(calls));
    c = (mp_cpu){.pc = TEXT, .nzcv = 0x60000000};
    c.x[17] = TEXT + 16;
    assert(run(&c, &m, 2) == MP_CPU_LIMIT && c.pc == TEXT + 12 && c.x[30] == TEXT + 8);
    assert(run(&c, &m, 2) == MP_CPU_LIMIT && c.pc == TEXT + 16 && c.x[30] == TEXT + 8);
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 8 && c.x[30] == TEXT + 20);
    assert(c.nzcv == 0x60000000);
    c.pc = TEXT + 16;
    c.x[30] = TEXT + 1;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 16 && c.x[30] == TEXT + 1);
    c.pc = TEXT + 8;
    c.x[17] = TEXT + 2;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 8 && c.x[30] == TEXT + 1);
    c.pc = TEXT + 20;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == 0 && c.x[30] == TEXT + 1);
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == 0);
    c.pc = TEXT + 24;
    assert(run(&c, &m, 2) == MP_CPU_FAULT && c.pc == 0 && c.x[30] == TEXT + 28);
    for (size_t i = 7; i < WORDS(calls); ++i) {
        c.pc = TEXT + i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + i * 4);
    }
}

static void check_thread_pointer(void)
{
    const uint32_t program[] = {
        0xd53bd045, /* mrs x5, tpidr_el0 */
        0xd51bd040, /* msr tpidr_el0, x0 */
        0xd4001001, /* svc #0x80: yield before using the pointer */
        0xd53bd046, /* mrs x6, tpidr_el0 */
        0xf94004c7, /* ldr x7, [x6,#8] */
        0x910004e7, /* add x7,x7,#1 */
        0xf90004c7, /* str x7,[x6,#8] */
        0xd53bd05f, /* mrs xzr, tpidr_el0 */
        0xd51bd05f, /* msr tpidr_el0, xzr */
        RET,
        0xd51bd062, /* msr tpidrro_el0, x2 (not writable from EL0) */
        0xd518d083, /* msr tpidr_el1, x3 */
        0xd538d084  /* mrs x4, tpidr_el1 */
    };
    memory m = fixture(program, WORDS(program));
    m.data[8] = 14;
    m.data[40] = 41;
    /* Two threads sharing a guest address space, but not thread pointers. */
    mp_cpu a = {.pc = TEXT, .sp = DATA + 64, .nzcv = 0x60000000, .x = { DATA }};
    mp_cpu b = a;
    b.tpidr_el0 = UINT64_MAX;
    b.x[0] = DATA + 32;
    assert(run(&a, &m, 3) == MP_CPU_SVC && !a.x[5] && a.tpidr_el0 == DATA);
    assert(run(&b, &m, 3) == MP_CPU_SVC && b.x[5] == UINT64_MAX);
    assert(b.tpidr_el0 == DATA + 32 && !m.reads && !m.writes);
    assert(run(&a, &m, 5) == MP_CPU_LIMIT && a.tpidr_el0 == DATA);
    assert(a.x[6] == DATA && a.x[7] == 15 && m.data[8] == 15 && m.data[40] == 41);
    assert(run(&b, &m, 7) == MP_CPU_EXIT && !b.tpidr_el0 && b.x[7] == 42);
    assert(m.data[40] == 42 && a.tpidr_el0 == DATA && m.reads == 2 && m.writes == 2);
    assert(run(&a, &m, 2) == MP_CPU_EXIT && !a.tpidr_el0);
    assert(a.sp == DATA + 64 && a.nzcv == 0x60000000);
    /* The value is opaque. Only a later guest memory instruction can fault. */
    a.pc = TEXT + 4;
    a.x[0] = UINT64_MAX;
    a.tpidrro_el0 = DATA + 16;
    assert(run(&a, &m, 2) == MP_CPU_SVC && a.tpidr_el0 == UINT64_MAX);
    assert(run(&a, &m, 2) == MP_CPU_FAULT && a.pc == TEXT + 16);
    assert(a.x[6] == UINT64_MAX && a.x[7] == 15 && m.reads == 2);
    for (size_t i = 10; i < WORDS(program); ++i) {
        a.pc = TEXT + i * 4;
        assert(run(&a, &m, 1) == MP_CPU_UNSUPPORTED && a.pc == TEXT + i * 4);
        assert(a.tpidr_el0 == UINT64_MAX && a.tpidrro_el0 == DATA + 16 && !a.x[2] && !a.x[4]);
    }
}

static void check_thread_data(void)
{
    /* Only MRS of the guest's read-only register is admitted. A read is
       opaque, including for XZR, and never fetches host thread state. */
    for (unsigned rt = 0; rt < 32; ++rt) {
        const uint32_t code[] = {0xd53bd060u | rt, 0xd51bd060u | rt};
        memory m = fixture(code, WORDS(code));
        mp_cpu c = {.pc = TEXT, .sp = DATA + 64, .nzcv = 0xa0000000,
                    .tpidr_el0 = 17, .tpidrro_el0 = UINT64_C(0xabcd123456789def)};
        assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == TEXT + 4);
        for (unsigned i = 0; i < 31; ++i)
            assert(c.x[i] == (i == rt ? c.tpidrro_el0 : 0));
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + 4);
        assert(c.tpidrro_el0 == UINT64_C(0xabcd123456789def) && c.tpidr_el0 == 17);
        assert(c.sp == DATA + 64 && c.nzcv == 0xa0000000 && !m.reads && !m.writes);
    }
    const uint32_t code[] = {
        0xd53bd062, /* mrs x2, tpidrro_el0 */
        0xf9400443, /* ldr x3, [x2,#8] */
        RET
    };
    memory m = fixture(code, WORDS(code));
    mp_cpu c = {.pc = TEXT, .tpidr_el0 = DATA, .tpidrro_el0 = DATA + 56};
    c.x[3] = 71;
    assert(run(&c, &m, 3) == MP_CPU_FAULT && c.pc == TEXT + 4);
    assert(c.x[2] == DATA + 56 && c.x[3] == 71 && m.reads == 1 && !m.writes);
}

static void check_frames(void)
{
    const uint32_t program[] = {
        0xa9bf7bfd, /* stp x29,x30,[sp,#-16]! */
        0x910003fd, /* mov x29,sp */
        0x94000003, /* bl function */
        0xa8c17bfd, /* ldp x29,x30,[sp],#16 */
        RET,
        0x29be07e0, /* function: stp w0,w1,[sp,#-16]! */
        0x28c20fe2, /* ldp w2,w3,[sp],#16 */
        0x0b030040, /* add w0,w2,w3 */
        RET
    };
    memory m = fixture(program, WORDS(program));
    memset(m.data, 0xcc, sizeof m.data);
    mp_cpu c = {.pc = TEXT, .sp = DATA + 64, .tpidr_el0 = 11, .nzcv = 0x20000000};
    c.x[0] = UINT64_C(0xabcdef0100000012);
    c.x[1] = 24;
    c.x[2] = c.x[3] = UINT64_MAX;
    c.x[29] = UINT64_C(0x1122334455667788);
    assert(run(&c, &m, 4) == MP_CPU_LIMIT && c.pc == TEXT + 24);
    assert(c.sp == DATA + 32 && c.x[29] == DATA + 48 && c.x[30] == TEXT + 12);
    assert(m.data[32] == 18 && m.data[36] == 24 && m.data[40] == 0xcc);
    assert(m.data[48] == 0x88 && m.data[55] == 0x11 && m.data[56] == 0);
    assert(run(&c, &m, 5) == MP_CPU_EXIT && c.x[0] == 42 && c.sp == DATA + 64);
    assert(c.x[2] == 18 && c.x[3] == 24 && !c.x[30]);
    assert(c.x[29] == UINT64_C(0x1122334455667788) && c.tpidr_el0 == 11);
    assert(c.nzcv == 0x20000000 && m.reads == 2 && m.writes == 2);
}

static void check_pairs(void)
{
    const uint32_t program[] = {
        0xa93f7c80, /* stp x0,xzr,[x4,#-16] */
        0xa97f149f, /* ldp xzr,x5,[x4,#-16] */
        0x28bf9d06, /* stp w6,w7,[x8],#-4 */
        0x29c0a909, /* ldp w9,w10,[x8,#4]! */
        0xa9bf7fff  /* stp xzr,xzr,[sp,#-16]! */
    };
    memory m = fixture(program, WORDS(program));
    memset(m.data, 0xcc, sizeof m.data);
    mp_cpu c = {.pc = TEXT, .sp = DATA + 64};
    c.x[0] = c.x[5] = UINT64_MAX;
    c.x[4] = DATA + 16;
    c.x[8] = DATA + 23;
    c.x[6] = 17;
    c.x[7] = 45;
    assert(run(&c, &m, 3) == MP_CPU_LIMIT && c.x[4] == DATA + 16 && !c.x[5]);
    assert(m.data[0] == 255 && m.data[8] == 0 && m.data[16] == 0xcc);
    assert(c.x[8] == DATA + 19 && m.data[23] == 17 && m.data[27] == 45);
    assert(run(&c, &m, 2) == MP_CPU_LIMIT && c.x[8] == DATA + 23 && c.sp == DATA + 48);
    assert(c.x[9] == 17 && c.x[10] == 45);
    for (size_t i = 48; i < sizeof m.data; ++i) assert(!m.data[i]);
    const uint32_t limits[] = {
        0xa9200480, /* stp x0,x1,[x4,#-512] */
        0xa95f8c82, /* ldp x2,x3,[x4,#504] */
        0x29200480, /* stp w0,w1,[x4,#-256] */
        0x295f8c82  /* ldp w2,w3,[x4,#252] */
    };
    m = fixture(limits, WORDS(limits));
    c.pc = TEXT;
    c.x[1] = UINT64_C(0x0123456789abcdef);
    c.x[4] = DATA + 512;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && m.data[15] == 1);
    c.x[4] = DATA - 504;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[2] == c.x[0] && c.x[3] == c.x[1]);
    c.x[4] = DATA + 256;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && m.data[7] == 0x89);
    c.x[4] = DATA - 252;
    assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.x[2] == UINT32_MAX && c.x[3] == 0x89abcdef);
}

static void check_pair_faults(void)
{
    const uint32_t program[] = {
        0xa9bf7bfd, /* stp x29,x30,[sp,#-16]! */
        0xa8c17bfd, /* ldp x29,x30,[sp],#16 */
        0xa8810480, /* stp x0,x1,[x4],#16 */
        0xa9400480, /* ldp x0,x1,[x4] */
        0xa8400480, 0xa8000480, /* ldnp/stnp */
        0xad400480, 0x69400480, /* SIMD ldp, ldpsw */
        0xa9400080,             /* ldp x0,x0,[x4] */
        0xa8810484,             /* stp x4,x1,[x4],#16 */
        0xa9c01080              /* ldp x0,x4,[x4,#0]! */
    };
    memory m = fixture(program, WORDS(program));
    m.writable = 56; /* First register fits, but not both. */
    mp_cpu c = {.pc = TEXT, .sp = DATA + 64};
    c.x[29] = c.x[30] = UINT64_MAX;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT && c.sp == DATA + 64);
    assert(m.writes == 1 && !m.reads);
    for (size_t i = 0; i < sizeof m.data; ++i) assert(!m.data[i]);
    c.sp = DATA + 24;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.sp == DATA + 24);
    c.sp = 0;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && !c.sp && m.writes == 1);
    c.pc += 4;
    c.sp = DATA + 64;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 4 && c.sp == DATA + 64);
    assert(c.x[29] == UINT64_MAX && c.x[30] == UINT64_MAX && m.reads == 1);
    c.pc += 4;
    c.x[4] = UINT64_MAX - 15; /* Data fits, but post-index writeback wraps. */
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.x[4] == UINT64_MAX - 15);
    c.pc += 4;
    c.x[4] = UINT64_MAX - 14; /* The final byte of the pair would wrap. */
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 12);
    c.x[4] = DATA;
    for (size_t i = 4; i < WORDS(program); ++i) {
        c.pc = TEXT + 4 * i;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == TEXT + 4 * i);
        assert(c.x[4] == DATA && !c.x[0] && !c.x[1]);
    }
    assert(m.writes == 1 && m.reads == 1);
}

static void check_faults(void)
{
    const uint32_t program[] = {
        0xf9000081, /* str x1,[x4] */
        0xf9400081, /* ldr x1,[x4] */
        0xf94003e1, /* ldr x1,[sp] */
        0xf9000481, /* str x1,[x4,#8] */
        0xd65f0080, /* ret x4 */
        0x97fffffa, /* bl -24 */
        0xf9800081, /* prfm, not a store */
        0x3d800081, /* str q1, not an integer store */
        0x54000010  /* bc.eq (not b.eq) */
    };
    memory m = fixture(program, WORDS(program));
    mp_cpu c = {.pc = TEXT, .sp = DATA, .nzcv = 0x60000000};
    c.x[1] = UINT64_MAX;
    c.x[4] = DATA + 28;
    m.writable = 32; /* Second half read-only; do not store even a prefix. */
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT);
    assert(m.writes == 1 && m.reads == 0);
    for (size_t i = 0; i < sizeof m.data; ++i) assert(!m.data[i]);
    assert(mp_cpu_run_mapped(&c, 1, fetch, load, NULL, &m) == MP_CPU_FAULT);
    c.x[4] = UINT64_MAX - 6;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && m.writes == 1);
    c.pc += 4;
    c.x[4] = DATA - 1;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 4);
    assert(c.x[1] == UINT64_MAX && c.nzcv == 0x60000000 && m.reads == 1);
    assert(mp_cpu_run_mapped(&c, 1, fetch, NULL, store, &m) == MP_CPU_FAULT);
    c.pc += 4;
    c.sp += 8;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && m.reads == 1);
    c.pc += 4;
    c.x[4] = UINT64_MAX - 7;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && m.writes == 1);
    c.pc += 4;
    c.x[4] = TEXT + 1;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT + 16);
    c.x[4] = 0;
    c.x[30] = 28;
    assert(run(&c, &m, 1) == MP_CPU_EXIT && c.pc == TEXT + 16);
    m.text = 0;
    c.pc = 20;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == 20 && c.x[30] == 28);
    for (size_t i = 6; i < WORDS(program); ++i) {
        c.pc = i * 4;
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == i * 4);
    }
    c.pc = TEXT;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == TEXT);
    assert(run(NULL, &m, 1) == MP_CPU_FAULT);
    assert(mp_cpu_run_mapped(&c, 1, NULL, load, store, &m) == MP_CPU_FAULT);
    const unsigned count = m.fetches;
    c.pc = TEXT + 2;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && m.fetches == count);
    c.pc = UINT64_MAX - 3;
    assert(run(&c, &m, 1) == MP_CPU_FAULT && m.fetches == count);
    assert(m.writes == 1 && m.reads == 1);
}

static uint32_t ldr_literal_w(int32_t displacement, unsigned wt)
{
    assert(!(displacement % 4) && displacement >= -1048576 && displacement <= 1048572);
    return 0x18000000u | (((uint32_t)(displacement / 4) & 0x7ffffu) << 5) | wt;
}

static int partial_literal_read(void *ctx, uint64_t address, uint8_t *bytes, size_t n)
{
    memory *m = ctx;
    assert(address == DATA + 60 && n == 4);
    ++m->reads;
    /* The first three bytes are mapped, but not the last. Not success. */
    memset(bytes, 0x5a, 3);
    return -1;
}

static void check_literal_w(void)
{
    const int32_t delta[] = {-1048576, -12, -4, 0, 4, 12, 1048572};
    for (size_t i = 0; i < WORDS(delta); ++i) {
        for (unsigned wt = 0; wt <= 31; ++wt) {
            uint32_t word = ldr_literal_w(delta[i], wt);
            memory m = fixture(&word, 1);
            m.text = DATA - (uint64_t)(int64_t)delta[i];
            m.data[0] = 0x98;
            m.data[1] = 0xba;
            m.data[2] = 0xdc;
            m.data[3] = 0xfe;
            /* SP alignment is irrelevant to this PC-relative instruction. */
            mp_cpu c = {.pc = m.text, .sp = DATA + 3, .nzcv = 0xa0000000,
                        .tpidr_el0 = 0x1234, .tpidrro_el0 = 0x5678};
            for (unsigned j = 0; j < 31; ++j) c.x[j] = UINT64_MAX - j;
            assert(run(&c, &m, 1) == MP_CPU_LIMIT && c.pc == m.text + 4);
            for (unsigned j = 0; j < 31; ++j)
                assert(c.x[j] == (j == wt ? UINT64_C(0xfedcba98) : UINT64_MAX - j));
            assert(c.sp == DATA + 3 && c.nzcv == 0xa0000000 &&
                   c.tpidr_el0 == 0x1234 && c.tpidrro_el0 == 0x5678);
            assert(m.fetches == 1 && m.reads == 1 && !m.writes);
        }
    }
    /* Denial updates no register, flag or PC, including a WZR load. */
    for (unsigned wt = 30; wt <= 31; ++wt) {
        uint32_t word = ldr_literal_w(-12, wt);
        memory m = fixture(&word, 1);
        m.text = DATA + 72;
        mp_cpu c = {.pc = m.text, .sp = DATA + 3, .nzcv = 0xe0000000};
        c.x[30] = UINT64_MAX;
        assert(mp_cpu_run_mapped(&c, 1, fetch, partial_literal_read, store, &m) == MP_CPU_FAULT);
        assert(c.pc == m.text && c.x[30] == UINT64_MAX && c.nzcv == 0xe0000000 &&
               c.sp == DATA + 3 && m.reads == 1 && !m.writes);
        assert(mp_cpu_run_mapped(&c, 1, fetch, NULL, store, &m) == MP_CPU_FAULT);
        assert(c.pc == m.text && c.x[30] == UINT64_MAX && m.reads == 1 && !m.writes);
        m.text = c.pc = DATA - 8; /* Ordinary callback rejects before the data map. */
        assert(run(&c, &m, 1) == MP_CPU_FAULT && c.pc == m.text && m.reads == 2 &&
               c.x[30] == UINT64_MAX && !m.writes);
    }
    const uint64_t wrap[] = {0, UINT64_MAX - 7};
    const int32_t bad_delta[] = {-4, 8};
    for (size_t i = 0; i < WORDS(wrap); ++i) {
        uint32_t word = ldr_literal_w(bad_delta[i], 8);
        memory m = fixture(&word, 1);
        m.text = wrap[i];
        mp_cpu c = {.pc = m.text};
        c.x[8] = 42;
        assert(run(&c, &m, 1) == MP_CPU_FAULT && m.fetches == 1 &&
               c.pc == m.text && c.x[8] == 42 && !m.reads && !m.writes);
    }
    const uint32_t unsupported[] = {
        0x58000000, 0x98000000, 0xd8000000, /* LDR X, LDRSW, PRFM literals */
        0x1c000000, 0x5c000000, 0x9c000000  /* LDR S, D, Q literals */
    };
    memory m = fixture(unsupported, WORDS(unsupported));
    for (size_t i = 0; i < m.count; ++i) {
        mp_cpu c = {.pc = m.text + i * 4};
        assert(run(&c, &m, 1) == MP_CPU_UNSUPPORTED && c.pc == m.text + i * 4 &&
               !m.reads && !m.writes);
    }
}

static void check_legacy(void)
{
    const uint32_t extended[] = {
        0xf9000081, 0xf9400081, 0x94000001, 0xd65f0080, 0x7100041f, 0x54000040,
        0x10000070, 0xb0000010, 0xd61f0200, 0xd63f0200, 0xd53bd045, 0xd51bd040, 0xd53bd062, 0xd51bd062,
        0xa9bf7bfd, 0xa8c17bfd, 0x29be07e0, 0x28c20fe2,
        0xf81f0ffe, 0xf84107fe, 0xf8000084, 0xf8400084,
        0x36000040, 0xb7fc0000, 0x12000000, 0x927cec1f, 0xb2704fe8, 0x3200001f,
        0xeb0103e2, 0x6b1f005f, 0xeb09015f, 0x18ffdca8, 0x7200051f, 0xfa579340
    };
    mp_cpu c = {.pc = TEXT};
    for (size_t i = 0; i < WORDS(extended); ++i) {
        uint8_t bytes[4];
        for (unsigned j = 0; j < 4; ++j) bytes[j] = (uint8_t)(extended[i] >> (8 * j));
        assert(mp_cpu_run(&c, bytes, 4, TEXT, 1) == MP_CPU_UNSUPPORTED);
        assert(mp_cpu_emit_arm64(bytes, 4, NULL, 0) == 0);
    }
}

typedef struct {
    int accept;
    size_t calls, words, longest;
} block_stats;

/* Use the contiguous interpreter as a portable stand-in, not as native JIT.
   Corrupt scratch state deliberately to exercise both commit boundaries. */
static int test_block(void *ctx, mp_cpu *state, const uint8_t *text, size_t size)
{
    block_stats *s = ctx;
    assert(size && !(size & 3) && size <= 64 * 4);
    assert(mp_cpu_emit_arm64(text, size, NULL, 0) != 0);
    ++s->calls;
    s->words += size / 4;
    if (size / 4 > s->longest) s->longest = size / 4;
    if (s->accept == 1) {
        assert(mp_cpu_run(state, text, size, state->pc, size / 4) == MP_CPU_LIMIT);
    } else {
        state->x[0] = state->sp = UINT64_MAX;
    }
    state->pc = state->tpidr_el0 = state->tpidrro_el0 = UINT64_MAX;
    state->nzcv = UINT32_MAX;
    return s->accept;
}

static block_stats compare_backend(memory m, mp_cpu initial, size_t budget, int accept)
{
    mp_cpu a = initial, b = initial;
    memory reference = m;
    block_stats stats = {.accept = accept};
    mp_cpu_stop expected = run(&a, &reference, budget);
    mp_cpu_stop got = mp_cpu_run_mapped_with_backend(&b, budget, fetch, load, store,
                                                    &m, test_block, &stats);
    assert(got == expected && a.pc == b.pc && a.sp == b.sp && a.nzcv == b.nzcv);
    assert(a.tpidr_el0 == b.tpidr_el0 && a.tpidrro_el0 == b.tpidrro_el0);
    assert(!memcmp(a.x, b.x, sizeof a.x));
    assert(m.fetches == reference.fetches && m.reads == reference.reads);
    assert(m.writes == reference.writes && !memcmp(m.data, reference.data, sizeof m.data));
    return stats;
}

static void check_logical_backend(void)
{
    const uint32_t code[] = {
        0x8a010002, 0x0a010003, /* and x2,x0,x1; and w3,w0,w1 */
        0xaa010004, 0x2a010005, /* orr x4,x0,x1; orr w5,w0,w1 */
        0xca010006, 0x4a010007, /* eor x6,x0,x1; eor w7,w0,w1 */
        0xca010000,             /* eor x0,x0,x1 */
        0x54000041, 0, RET      /* b.ne +8 (preserved flags); skipped; ret */
    };
    const mp_cpu start = {.pc = TEXT, .sp = DATA, .tpidr_el0 = 7, .nzcv = 0xb0000000,
                          .x = {UINT64_C(0xff00ff00f0f0f0f0), UINT64_C(0x0f0f0f0f33333333)}};
    mp_cpu ref = start;
    memory m = fixture(code, WORDS(code));
    assert(run(&ref, &m, 9) == MP_CPU_EXIT && ref.pc == TEXT + 36);
    assert(ref.x[2] == UINT64_C(0x0f000f0030303030) && ref.x[3] == 0x30303030);
    assert(ref.x[4] == UINT64_C(0xff0fff0ff3f3f3f3) && ref.x[5] == 0xf3f3f3f3);
    assert(ref.x[6] == UINT64_C(0xf00ff00fc3c3c3c3) && ref.x[7] == 0xc3c3c3c3);
    assert(ref.x[0] == ref.x[6] && ref.sp == DATA && ref.nzcv == start.nzcv);
    assert(m.fetches == 9 && !m.reads && !m.writes);
    for (int mode = -1; mode <= 1; ++mode) {
        for (size_t budget = 0; budget <= 9; ++budget) {
            block_stats s = compare_backend(fixture(code, WORDS(code)), start, budget, mode);
            assert(s.calls == (budget != 0) && s.words == (budget < 7 ? budget : 7));
        }
    }

    const uint32_t shifted[] = {
        0x8a01fc02, 0x0a017c03, /* and x2,x0,x1,lsl #63; and w3,w0,w1,lsl #31 */
        0xaa018004, 0x2a011c05, /* orr x4,x0,x1,lsl #32; orr w5,w0,w1,lsl #7 */
        0xca010406, 0x4a010407, /* eor x6,x0,x1,lsl #1; eor w7,w0,w1,lsl #1 */
        0xca011000, RET         /* eor x0,x0,x1,lsl #4 */
    };
    m = fixture(shifted, WORDS(shifted));
    ref = start;
    assert(run(&ref, &m, 8) == MP_CPU_EXIT && ref.pc == TEXT + 28);
    assert(ref.x[2] == UINT64_C(0x8000000000000000) && ref.x[3] == 0x80000000);
    assert(ref.x[4] == UINT64_C(0xff33ff33f0f0f0f0) && ref.x[5] == 0xf9f9f9f0);
    assert(ref.x[6] == UINT64_C(0xe11ee11e96969696) && ref.x[7] == 0x96969696);
    assert(ref.x[0] == UINT64_C(0x0ff00ff3c3c3c3c0) && ref.nzcv == start.nzcv);
    for (int mode = -1; mode <= 1; ++mode) {
        block_stats s = compare_backend(fixture(shifted, WORDS(shifted)), start, 8, mode);
        assert(s.calls == 1 && s.words == 7);
    }

    const uint32_t boundary[] = {0xca010000, 0xb2400000, 0xca010000, RET};
    for (int mode = -1; mode <= 1; ++mode) {
        block_stats s = compare_backend(fixture(boundary, WORDS(boundary)), start, 4, mode);
        assert(s.calls == 2 && s.words == 2); /* ORR immediate remains interpreted. */
    }

    const uint32_t rejected[] = {
        0x8a410400, 0x2a410000, 0xca810000, 0xaac103e0, /* LSR #1, LSR, ASR, ROR */
        0x2a0183e0, 0x4a01fc00, /* reserved ORR WZR shift by 32, EOR W shift by 63 */
        0x0a018000, 0x6a010000, 0xea01001f, /* reserved W shift, ANDS, TST */
        0xaa2103e0, 0x8a210000, 0x4a210000, /* MVN, BIC, EON */
        0x12400000, 0x32400000, 0xd2400000  /* reserved AND/ORR W, EOR immediate */
    };
    for (size_t i = 0; i < WORDS(rejected); ++i) {
        const uint32_t prefix[] = {0xca010000, rejected[i], RET};
        m = fixture(prefix, WORDS(prefix));
        ref = start;
        assert(run(&ref, &m, 3) == MP_CPU_UNSUPPORTED && ref.pc == TEXT + 4);
        assert(ref.x[0] == (start.x[0] ^ start.x[1]) && ref.nzcv == start.nzcv);
        for (int mode = -1; mode <= 1; ++mode) {
            block_stats s = compare_backend(fixture(prefix, WORDS(prefix)), start, 3, mode);
            assert(s.calls == 1 && s.words == 1);
        }
    }
}

static void check_mapped_backend(void)
{
    const uint32_t tail[] = {
        0xd10043ff, /* sub sp,sp,#16 */
        0xf90003e0, /* str x0,[sp] */
        0xd2800021, /* mov x1,#1 */
        0xd53bd045, /* mrs x5,tpidr_el0 */
        0x91000421, /* add x1,x1,#1 */
        0xf94003e2, /* ldr x2,[sp] */
        0x910043ff, /* add sp,sp,#16 */
        0xf100083f, /* cmp x1,#2 */
        0x54000040, /* b.eq +8 */
        0,          /* skipped */
        0x91000442, /* add x2,x2,#1 */
        0xd4001001, /* svc #0x80 */
        0x91000442, /* add x2,x2,#1 */
        RET,
        0xd503201f, /* nop */
        0,          /* unsupported */
        0xd503201f  /* nop then unmapped fetch */
    };
    uint32_t program[65 + WORDS(tail)];
    for (size_t i = 0; i < 65; ++i) program[i] = 0x91000400; /* add x0,x0,#1 */
    memcpy(program + 65, tail, sizeof tail);
    const memory clean = fixture(program, WORDS(program));
    const mp_cpu start = {.pc = TEXT, .sp = DATA + 64, .nzcv = 0x30000000, .tpidr_el0 = DATA};
    for (int accept = -1; accept <= 1; ++accept) {
        for (size_t n = 0; n <= WORDS(program); ++n) {
            block_stats s = compare_backend(clean, start, n, accept);
            if (n <= 66) assert(s.words == n && s.calls == (n + 63) / 64);
            if (n >= 64) assert(s.longest == 64);
            if (n >= 76) assert(s.words == 70 && s.calls == 6);
        }
        memory fail_store = clean;
        fail_store.writable = 48;
        assert(compare_backend(fail_store, start, 67, accept).words == 66);
        /* Resume after service; also test unsupported and unmapped boundaries. */
        for (size_t i = 12; i <= 16; i += 2) {
            mp_cpu c = start;
            c.pc = TEXT + (65 + i) * 4;
            assert(compare_backend(clean, c, 3, accept).words == 1);
        }
        memory edge = clean;
        mp_cpu c = start;
        c.pc = edge.text = UINT64_MAX - 7;
        assert(compare_backend(edge, c, 2, accept).words == 1);
    }
}

static int alternating_block(void *ctx, mp_cpu *state, const uint8_t *text, size_t size)
{
    static const int outcomes[] = {1, 0, -1};
    block_stats *s = ctx;
    s->accept = outcomes[s->calls % WORDS(outcomes)];
    return test_block(ctx, state, text, size);
}

static void check_lookahead(void)
{
    /* Each mapped-only boundary must have the same effect after an accelerated
       prefix as it does when fetched normally, including constrained overlaps. */
    const uint32_t boundaries[] = {
        0xd53bd045, 0xd51bd040, 0xf9000081, 0xf9400081, /* TPIDR, STR, LDR */
        0xd53bd062, 0xd51bd062, /* TPIDRRO read, unsupported write */
        0xa9bf07e0, 0xa8c10fe2, 0xa9400080, /* STP, LDP, duplicate destination */
        0x38606882, 0x38602882, /* LDRB W2,[X4,X0], reserved index extension */
        0xf81f0ffe, 0xf84107fe, 0xf8000084, 0xf8400084, /* STR!, LDR post, STUR, LDUR */
        0x927cec1f, 0x1240001f, /* AND SP, reserved AND WSP */
        0x360fffe0, 0x37f80040, /* TBZ w0,#1,-4 and TBNZ w0,#31,+8 */
        0x94000003, 0x10000070, 0xb0000010, /* BL, ADR, ADRP */
        0xd61f0080, 0xd63f0080, 0xd65f0080, /* BR, BLR, RET X4 */
        0xeb01001f, 0x6b410402, 0xeb810402, 0xebc10402, /* CMP, SUBS LSR, ASR, reserved */
        0x7100041f, 0x54000040, 0xd4001001, RET, 0x52c00000 /* invalid MOVZ */
    };
    mp_cpu start = {.pc = TEXT, .sp = DATA + 32, .tpidr_el0 = DATA + 16, .tpidrro_el0 = DATA};
    start.x[0] = 1;
    start.x[1] = 33;
    start.x[4] = DATA;
    for (size_t i = 0; i < WORDS(boundaries); ++i) {
        const uint32_t code[] = {0x91000400, boundaries[i]};
        memory m = fixture(code, WORDS(code));
        for (int mode = -1; mode <= 1; ++mode) {
            block_stats s = compare_backend(m, start, 2, mode);
            assert(s.calls == 1 && s.words == 1);
        }
    }

    /* Same guest PCs, different code and stacks. Interleave accepting,
       declining and erroring blocks, then replace code between calls. */
    uint32_t code[] = {
        0x91000400, 0x91000421, /* add x0,x0,#1; add x1,x1,#1 */
        0xa9bf07e0,             /* stp x0,x1,[sp,#-16]! */
        0xd2800540,             /* mov x0,#42 */
        0xa8c10fe2,             /* ldp x2,x3,[sp],#16 */
        0x8b030040,             /* add x0,x2,x3 */
        0xd4001001,             /* svc #0x80 */
        0x17fffff9              /* b -28 */
    };
    uint32_t peer[WORDS(code)];
    memcpy(peer, code, sizeof peer);
    peer[0] = 0x91001400; /* add x0,x0,#5 */
    memory m[] = {fixture(code, WORDS(code)), fixture(peer, WORDS(peer))};
    mp_cpu states[] = {{.pc = TEXT, .sp = DATA + 64}, {.pc = TEXT, .sp = DATA + 64}};
    block_stats stats = {0};
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned task = i % 2;
        if (i == 2) code[0] = 0x91001c00; /* add x0,x0,#7 */
        if (i == 3) m[task].writable = 56; /* Second half of STP fails. */
        mp_cpu ref = states[task], *c = &states[task];
        memory original = m[task];
        const mp_cpu_stop expected = run(&ref, &original, 8);
        const mp_cpu_stop actual = mp_cpu_run_mapped_with_backend(
            c, 8, fetch, load, store, &m[task], alternating_block, &stats);
        assert(expected == actual && actual == (i == 3 ? MP_CPU_FAULT : MP_CPU_SVC));
        assert(ref.pc == c->pc && ref.sp == c->sp && !memcmp(ref.x, c->x, sizeof ref.x));
        assert(ref.nzcv == c->nzcv && ref.tpidr_el0 == c->tpidr_el0);
        assert(original.fetches == m[task].fetches && original.reads == m[task].reads);
        assert(original.writes == m[task].writes && !memcmp(original.data, m[task].data, sizeof original.data));
    }
    assert(stats.calls == 10 && stats.words == 14);
    assert(states[0].x[0] == 11 && m[0].data[48] == 9 && m[0].data[56] == 2);
    assert(states[1].pc == TEXT + 8 && states[1].sp == DATA + 64);
    assert(m[1].data[48] == 5 && m[1].data[56] == 1);
}

/* Only read the isolated __text bytes of the local, freestanding C fixture. */
static size_t read_compiled(const char *path, uint32_t code[64])
{
    FILE *file = fopen(path, "rb");
    uint8_t bytes[256];
    assert(file);
    size_t n = fread(bytes, 1, sizeof bytes, file);
    assert(n && !(n & 3) && feof(file) && !ferror(file));
    fclose(file);
    for (size_t i = 0; i < n; i += 4) {
        uint32_t w = 0;
        for (unsigned j = 0; j < 4; ++j) w |= (uint32_t)bytes[i + j] << (8 * j);
        code[i / 4] = w;
    }
    return n / 4;
}

static void check_compiled_vector(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned seen = 0;
    for (size_t i = 0; i < words; ++i) {
        const uint32_t w = code[i];
        if ((w & 0xffbffc00u) == 0xf8008400u) seen |= 1u << ((w >> 22) & 1);
    }
    assert(seen == 3); /* Found both post-index loads and stores with +8. */
    for (unsigned count = 0; count <= 4; ++count) {
        memory m = fixture(code, words);
        memset(m.data, 0xcc, sizeof m.data);
        uint64_t expected = 0;
        for (unsigned i = 0; i < 32; ++i) {
            m.data[i] = (uint8_t)(17 * i + 5);
            if (i < 8 * count) expected ^= (uint64_t)m.data[i] << (8 * (i % 8));
        }
        const mp_cpu start = {.pc = TEXT, .sp = DATA + 64, .x = {DATA + 32, DATA, count}};
        for (int accept = -1; accept <= 1; ++accept)
            assert(compare_backend(m, start, 128, accept).calls > 0);
        mp_cpu c = start;
        assert(run(&c, &m, 128) == MP_CPU_EXIT && c.x[0] == expected && c.sp == start.sp);
        assert(m.reads == count && m.writes == count);
        assert(!memcmp(m.data, m.data + 32, 8 * count));
        for (size_t i = 32 + 8 * count; i < sizeof m.data; ++i) assert(m.data[i] == 0xcc);
    }
    puts("CPU: compiled ARM64 Mach-O vector loop passed with 0–4 entries and backend parity");
}

static void check_compiled_slot(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned tests = 0;
    for (size_t i = 0; i < words; ++i)
        if ((code[i] & 0x7e000000u) == 0x36000000u) ++tests;
    assert(tests >= 2); /* Check compiler really emitted test-bit branches. */
    for (unsigned active = 0; active < 2; ++active) {
        for (unsigned ready = 0; ready < 2; ++ready) {
            const uint64_t value = UINT64_C(0x920085ac10de09ff);
            const uint64_t flags = active ? UINT64_C(1) << 63 : UINT64_MAX >> 1;
            const mp_cpu start = {.pc = TEXT, .sp = DATA + 64, .nzcv = 0x60000000,
                                  .x = {flags, active ? DATA : 0}};
            memory m = fixture(code, words);
            m.data[0] = ready ? 0x80 : 0x7f;
            for (unsigned i = 0; i < 8; ++i) m.data[8 + i] = (uint8_t)(value >> (8 * i));
            for (int accept = -1; accept <= 1; ++accept)
                for (size_t budget = 0; budget <= words; ++budget)
                    compare_backend(m, start, budget, accept);
            mp_cpu c = start;
            assert(run(&c, &m, 32) == MP_CPU_EXIT && c.sp == start.sp && c.nzcv == start.nzcv);
            assert(c.x[0] == ((active && ready) ? value : 0));
            assert(m.reads == active * (1 + ready) && !m.writes);
        }
    }
    puts("CPU: compiled ARM64 Mach-O slot flags passed, including inactive null table");
}

static void check_compiled_frame(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned aligns_sp = 0;
    for (size_t i = 0; i < words; ++i)
        if ((code[i] & 0xff80001fu) == 0x9200001fu) ++aligns_sp;
    assert(aligns_sp); /* Compiler-generated alignment, not just AND into a GPR. */
    for (unsigned misalignment = 0; misalignment < 16; ++misalignment) {
        for (unsigned top = 48; top <= 64; top += 16) {
            const uint64_t base = UINT64_C(0x138125670);
            mp_cpu start = {.pc = TEXT, .sp = DATA + top, .nzcv = 0x90000000,
                            .x = {base + misalignment, 5}};
            start.x[29] = UINT64_C(0x123456789af);
            memory m = fixture(code, words);
            for (int accept = -1; accept <= 1; ++accept)
                for (size_t budget = 0; budget <= words; ++budget)
                    compare_backend(m, start, budget, accept);
            mp_cpu c = start;
            assert(run(&c, &m, 64) == MP_CPU_EXIT && c.x[0] == base + 5);
            assert(c.sp == start.sp && c.x[29] == start.x[29] && !c.x[30]);
            assert(c.nzcv == start.nzcv && m.reads && m.writes);
        }
    }
    puts("CPU: compiled ARM64 Mach-O frame aligned the guest stack and restored SP/FP/LR");
}

static void check_compiled_metadata(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned scaled = 0;
    for (size_t i = 0; i < words; ++i)
        if ((code[i] & 0xffe0fc00u) == 0x8b000c00u) ++scaled;
    assert(scaled); /* The guest must multiply its dynamic index by eight. */
    const mp_cpu start = {.pc = TEXT, .sp = DATA, .x = {DATA}, .nzcv = 0xb0000000};
    for (unsigned argc = 0; argc <= 3; ++argc) {
        for (unsigned envc = 0; envc <= 3 - argc; ++envc) {
            memory m = fixture(code, words);
            m.data[0] = 1;
            m.data[8] = (uint8_t)argc;
            for (unsigned i = 0; i < argc; ++i) m.data[(2 + i) * 8] = 0xa1;
            for (unsigned i = 0; i < envc; ++i) m.data[(3 + argc + i) * 8] = 0xb2;
            const unsigned metadata = (4 + argc + envc) * 8;
            m.data[metadata] = 0xc3;
            for (int accept = -1; accept <= 1; ++accept)
                for (size_t budget = 0; budget <= 16; ++budget)
                    compare_backend(m, start, budget, accept);
            mp_cpu c = start;
            assert(run(&c, &m, 32) == MP_CPU_EXIT && c.x[0] == DATA + metadata);
            assert(m.reads == 2 + envc && !m.writes && c.sp == DATA && c.nzcv == start.nzcv);
        }
    }
    /* No envp terminator in guest memory: the next load must fault. */
    memory bad = fixture(code, words);
    memset(bad.data + 24, 1, sizeof bad.data - 24);
    mp_cpu c = start;
    assert(run(&c, &bad, 64) == MP_CPU_FAULT && bad.reads == 7 && !bad.writes);
    puts("CPU: compiled ARM64 Mach-O argument index and environment walk passed");
}

static void check_compiled_rebase(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned extracts = 0;
    for (size_t i = 0; i < words; ++i)
        if ((code[i] & 0xfffffc00u) == 0xd373f800u) ++extracts; /* UBFX #51,#12 */
    assert(extracts);
    const uint64_t base = UINT64_C(0x108000000);
    const mp_cpu start = {.pc = TEXT, .sp = DATA + 64, .x = {DATA, base}, .nzcv = 0x50000000};
    const unsigned pos[] = {0, 16, 40};
    for (unsigned count = 1; count <= WORDS(pos); ++count) {
        memory m = fixture(code, words);
        uint8_t expected[sizeof m.data];
        memset(m.data, 0x5a, sizeof m.data);
        memcpy(expected, m.data, sizeof expected);
        for (unsigned i = 0; i < count; ++i) {
            const uint64_t next = i + 1 < count ? (pos[i + 1] - pos[i]) / 4 : 0;
            const uint64_t tag = 0x80 + i, offset = UINT64_C(0xfffffffff) - i;
            const uint64_t raw = (next << 51) | (tag << 36) | offset;
            const uint64_t result = (tag << 56) + base + offset;
            for (unsigned b = 0; b < 8; ++b) {
                m.data[pos[i] + b] = (uint8_t)(raw >> (8 * b));
                expected[pos[i] + b] = (uint8_t)(result >> (8 * b));
            }
        }
        for (int accept = -1; accept <= 1; ++accept)
            for (size_t budget = 0; budget <= 64; ++budget)
                compare_backend(m, start, budget, accept);
        memory denied = m;
        denied.writable = 7;
        mp_cpu c = start;
        assert(run(&c, &denied, 64) == MP_CPU_FAULT && denied.writes == 1);
        assert(!memcmp(denied.data, m.data, sizeof m.data));
        c = start;
        assert(run(&c, &m, 64) == MP_CPU_EXIT && c.x[0] == count && c.sp == DATA + 64);
        assert(m.reads == count && m.writes == count && !memcmp(m.data, expected, sizeof expected));
    }
    puts("CPU: compiled ARM64 Mach-O plain offset chain walk and denied store passed");
}

/* Test only the one byte requested. This is not a host or guest commpage. */
static int clock_byte(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    memory *m = ctx;
    ++m->reads;
    if (address != UINT64_C(0xfffffc091) || length != 1) return 0;
    bytes[0] = m->data[0];
    return 1;
}

static void check_compiled_clock_flag(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    size_t mov = words, ldrb = words;
    for (size_t i = 0; i < words; ++i) {
        if ((code[i] & 0xff8003e0u) == 0xb20003e0u) mov = i; /* ORR Xd,XZR,#mask */
        if ((code[i] & 0xffc00000u) == 0x39400000u) ldrb = i;
    }
    assert(mov < ldrb && ldrb < words);
    for (unsigned slide = 0; slide <= 0x8000; slide += 0x4000) {
        memory m = fixture(code, words);
        m.text += slide;
        const mp_cpu start = {.pc = m.text, .sp = DATA, .nzcv = 0xb0000000, .x = {UINT64_MAX}};
        for (int accept = -1; accept <= 1; ++accept)
            for (size_t budget = 0; budget <= words; ++budget)
                compare_backend(m, start, budget, accept);

        /* Unmapped byte: stop on the load. Retry without replaying the
           address construction once the fixture supplies a byte. */
        mp_cpu c = start;
        assert(run(&c, &m, words) == MP_CPU_FAULT && c.pc == m.text + 4 * ldrb);
        assert(m.reads == 1 && !m.writes && m.fetches == ldrb + 1);
        for (unsigned flag = 0; flag < 256; ++flag) {
            memory retry = m;
            retry.data[0] = (uint8_t)flag;
            mp_cpu resumed = c;
            assert(mp_cpu_run_mapped(&resumed, words, fetch, clock_byte, NULL, &retry) == MP_CPU_EXIT);
            assert(resumed.x[0] == flag && resumed.nzcv == start.nzcv && resumed.sp == start.sp);
            assert(retry.reads == 2 && retry.fetches == words + 1 && !retry.writes);
        }
    }
    puts("CPU: compiled ARM64 clock flag address, denied read and one-byte retry passed");
}

static void check_compiled_chain_index(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    unsigned shifts = 0, products = 0;
    for (size_t i = 0; i < words; ++i) {
        if ((code[i] & 0xffe0fc00u) == 0x1b007c00u) ++products;
        if ((code[i] & 0xffe0e000u) == 0x8b204000u)
            shifts |= 1u << ((code[i] >> 10) & 7);
    }
    assert(products && (shifts & 6) == 6); /* Index u32 segment offsets, then u16 starts. */
    memory source = fixture(code, words);
    source.data[0] = 3;
    source.data[8] = 32; /* Only segment 1 has page starts. */
    source.data[32 + 5] = 0x40; /* 16 KiB */
    source.data[32 + 20] = 5;
    const uint64_t base = UINT64_C(0x1ffffc000);
    const unsigned expected[] = {0, 8, 0xffff, 0x1780, 0x3ff8};
    for (size_t i = 0; i < WORDS(expected); ++i) {
        source.data[54 + i * 2] = (uint8_t)expected[i];
        source.data[55 + i * 2] = (uint8_t)(expected[i] >> 8);
    }
    for (unsigned seg = 0; seg < 3; ++seg) {
        for (size_t page = 0; page <= WORDS(expected); ++page) {
            /* Poison upper halves so X-register LSL would fault. A
               missing segment must suppress even an out-of-bounds page. */
            const mp_cpu start = {.pc = TEXT, .sp = DATA + 64, .nzcv = 0xb0000000u,
                .x = {DATA, UINT64_C(0x1111111100000000) | seg,
                            UINT64_C(0x2222222200000000) | page, base}};
            for (int accept = -1; accept <= 1; ++accept)
                for (size_t n = 0; n <= words; ++n)
                    compare_backend(source, start, n, accept);
            mp_cpu c = start;
            memory m = source;
            mp_cpu_stop stop = run(&c, &m, 32);
            if (stop == MP_CPU_UNSUPPORTED)
                fprintf(stderr, "chain index: unsupported at guest +0x%llx\n",
                        (unsigned long long)(c.pc - TEXT));
            const int present = seg == 1 && page < WORDS(expected) && expected[page] != 0xffff;
            if (seg == 1 && page == WORDS(expected)) {
                assert(stop == MP_CPU_FAULT);
            } else {
                const uint64_t slot = present ? base + page * 16384 + expected[page] : 0;
                assert(stop == MP_CPU_EXIT && c.x[0] == slot);
            }
            assert(m.reads == 1u + (seg == 1) + present && !m.writes && c.sp == start.sp);
        }
    }
    puts("CPU: compiled guest chain slot address, absent segment/page and denied page passed");
}

static void check_compiled_thread_data(const char *path)
{
    uint32_t code[64];
    const size_t words = read_compiled(path, code);
    memory m = fixture(code, words);
    const uint64_t seed[] = {UINT64_C(0x11111111ffffffff), UINT64_C(0x22222222ffffffff)};
    mp_cpu threads[2];
    for (unsigned i = 0; i < 2; ++i) {
        threads[i] = (mp_cpu){.pc = TEXT, .x = {seed[i]}, .tpidr_el0 = UINT64_MAX,
                              .tpidrro_el0 = DATA + i * 32};
        assert(run(&threads[i], &m, words) == MP_CPU_SVC);
        /* Don't let a stale input or previously read base survive the yield. */
        memset(threads[i].x, 0, sizeof threads[i].x);
    }
    assert(!m.reads && m.writes == 2);
    for (unsigned i = 0; i < 2; ++i) {
        for (int mode = -1; mode <= 1; ++mode)
            for (size_t n = 0; n <= words; ++n)
                compare_backend(m, threads[i], n, mode);
        assert(run(&threads[i], &m, words) == MP_CPU_EXIT);
        assert(threads[i].x[0] == seed[i] + 1 && threads[i].tpidrro_el0 == DATA + i * 32);
    }
    assert(m.reads == 2 && m.writes == 2);
    memory denied = m;
    denied.writable = 47; /* Last byte of the second slot is read-only. */
    mp_cpu c = {.pc = TEXT, .x = {42}, .tpidrro_el0 = DATA + 32};
    assert(run(&c, &denied, words) == MP_CPU_FAULT && denied.writes == 3);
    assert(!memcmp(denied.data, m.data, sizeof m.data));
    puts("CPU: compiled ARM64 TPIDRRO guest slots across yield and denied store passed");
}

int main(int argc, char **argv)
{
    if (argc >= 2 && argc <= 9) {
        check_compiled_vector(argv[1]);
        if (argc >= 3) check_compiled_slot(argv[2]);
        if (argc >= 4) check_compiled_frame(argv[3]);
        if (argc >= 5) check_compiled_metadata(argv[4]);
        if (argc >= 6) check_compiled_rebase(argv[5]);
        if (argc >= 7) check_compiled_clock_flag(argv[6]);
        if (argc >= 8) check_compiled_chain_index(argv[7]);
        if (argc == 9) check_compiled_thread_data(argv[8]);
        return 0;
    }
    check_nested();
    check_ldrb_register();
    check_imm9();
    check_imm9_faults();
    check_widths();
    check_flags();
    check_register_flags();
    check_ccmp_register_x();
    check_logical_masks();
    check_or_immediate();
    check_tst_alias();
    check_bit_branches();
    check_addressing();
    check_indirect();
    check_thread_pointer();
    check_thread_data();
    check_frames();
    check_pairs();
    check_pair_faults();
    check_faults();
    check_literal_w();
    check_legacy();
    check_logical_backend();
    check_mapped_backend();
    check_lookahead();
    puts("CPU mapped: calls, stacks, widths, W literals, signed offsets and writeback, immediate/register flags, X CCMP, AND/ORR and W TST masks, bit branches, addressing, thread pointers, W/X pairs, faults, legacy, backend parity passed");
    return 0;
}
