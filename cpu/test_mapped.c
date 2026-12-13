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

static void check_legacy(void)
{
    const uint32_t extended[] = {
        0xf9000081, 0xf9400081, 0x94000001, 0xd65f0080, 0x7100041f, 0x54000040,
        0x10000070, 0xb0000010, 0xd61f0200, 0xd63f0200
    };
    mp_cpu c = {.pc = TEXT};
    for (size_t i = 0; i < WORDS(extended); ++i) {
        uint8_t bytes[4];
        for (unsigned j = 0; j < 4; ++j) bytes[j] = (uint8_t)(extended[i] >> (8 * j));
        assert(mp_cpu_run(&c, bytes, 4, TEXT, 1) == MP_CPU_UNSUPPORTED);
        assert(mp_cpu_emit_arm64(bytes, 4, NULL, 0) == 0);
    }
}

int main(void)
{
    check_nested();
    check_widths();
    check_flags();
    check_addressing();
    check_indirect();
    check_faults();
    check_legacy();
    puts("CPU mapped: nested calls, private stacks, widths, flags, addressing, indirect calls, faults, legacy passed");
    return 0;
}
