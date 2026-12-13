#include "mp_guestargs.h"
#include "../cpu/mp_cpu.h"
#include "../startup/mp_startup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guestargs:%d: %s\n", __LINE__, #test); exit(1); \
} } while (0)
#define STACK UINT64_C(0x700000000)
#define CTOR UINT64_C(0x200000100)
#define APP UINT64_C(0x100000100)

typedef struct {
    uint8_t code[4 * MP_GUESTARGS_BUDGET], stack[8192], header[32], descriptor[32];
    size_t code_size, stack_size, header_size, fetched, blocks, words;
} memory;

static int copy_span(uint64_t address, uint8_t *dst, size_t n,
                     uint64_t base, const uint8_t *source, size_t size) {
    if (address < base || address - base >= size || n > size - (size_t)(address - base))
        return 0;
    memcpy(dst, source + (size_t)(address - base), n);
    return 1;
}

static int fetch(void *opaque, uint64_t address, uint8_t *dst, size_t n) {
    memory *m = opaque;
    ++m->fetched;
    return copy_span(address, dst, n, MP_GUESTARGS_ENTRY, m->code, m->code_size);
}

static int handoff_fetch(void *opaque, uint64_t address, uint8_t *dst, size_t n) {
    /* Constructor increments X4 and clobbers X14, so the loader must save
     * and restore the app address. App adds 40 to the incoming argc. */
    static const uint8_t ctor[] = {
        0x84, 0x04, 0x00, 0x91, 0x0e, 0x00, 0x80, 0xd2, 0xc0, 0x03, 0x5f, 0xd6
    };
    static const uint8_t app[] = {0x00, 0xa0, 0x00, 0x91, 0xc0, 0x03, 0x5f, 0xd6};
    return fetch(opaque, address, dst, n) ||
           copy_span(address, dst, n, CTOR, ctor, sizeof ctor) ||
           copy_span(address, dst, n, APP, app, sizeof app);
}

static int write_stack(void *opaque, uint64_t address, uint8_t *src, size_t n) {
    memory *m = opaque;
    if (address < STACK || address - STACK >= m->stack_size ||
        n > m->stack_size - (size_t)(address - STACK)) return 0;
    memcpy(m->stack + (size_t)(address - STACK), src, n);
    return 1;
}

static int read_data(void *opaque, uint64_t address, uint8_t *dst, size_t n) {
    memory *m = opaque;
    return copy_span(address, dst, n, STACK, m->stack, m->stack_size) ||
           copy_span(address, dst, n, MP_GUESTARGS_HEADER, m->header, m->header_size) ||
           copy_span(address, dst, n, MP_GUESTARGS_DESCRIPTOR, m->descriptor, sizeof m->descriptor);
}

/* Confirm every dispatched arithmetic block is translatable; never execute
 * emitted data here. Returning zero requires full interpreter fallback. */
static int observe(void *opaque, mp_cpu *cpu, const uint8_t *bytes, size_t n) {
    memory *m = opaque;
    (void)cpu;
    CHECK(mp_cpu_emit_arm64(bytes, n, NULL, 0) > 0);
    ++m->blocks;
    m->words += n / 4;
    return 0;
}

static void check_exit(memory *m, mp_cpu initial, unsigned expected) {
    mp_cpu ref = initial, fallback = initial;
    m->fetched = 0;
    CHECK(mp_cpu_run_mapped(&ref, MP_GUESTARGS_BUDGET, fetch, read_data, NULL, m) == MP_CPU_EXIT);
    size_t steps = m->fetched;
    CHECK(steps <= MP_GUESTARGS_BUDGET && ref.x[0] == expected);
    CHECK(ref.sp == initial.sp && ref.x[30] == 0 && ref.nzcv == initial.nzcv &&
          ref.tpidr_el0 == initial.tpidr_el0 && ref.x[1] == initial.x[1] &&
          ref.x[2] == initial.x[2] && ref.x[3] == initial.x[3]);
    m->fetched = m->blocks = m->words = 0;
    CHECK(mp_cpu_run_mapped_with_backend(&fallback, MP_GUESTARGS_BUDGET, fetch, read_data,
                                         NULL, m, observe, m) == MP_CPU_EXIT);
    CHECK(steps == m->fetched && !memcmp(ref.x, fallback.x, sizeof ref.x) &&
          ref.pc == fallback.pc && ref.sp == fallback.sp && ref.nzcv == fallback.nzcv &&
          ref.tpidr_el0 == fallback.tpidr_el0);
    if (expected == MP_GUESTARGS_OK)
        CHECK(steps == 38 && m->blocks == 8 && m->words == 17);
}

static void check_handoff(memory *m, mp_cpu initial) {
    const uint64_t fields[] = {1, MP_GUESTARGS_HEADER, CTOR, APP};
    uint8_t valid[32];
    for (size_t i = 0; i < 4; ++i)
        for (unsigned b = 0; b < 8; ++b)
            valid[8 * i + b] = (uint8_t)(fields[i] >> (8 * b));
    m->code_size = mp_guestargs_handoff_text(NULL, 0);
    CHECK(m->code_size == 232 && !mp_guestargs_handoff_text(m->code, m->code_size - 1));
    CHECK(mp_guestargs_handoff_text(m->code, sizeof m->code) == m->code_size);
    for (size_t i = 0; i < 4; ++i) {
        memcpy(m->descriptor, valid, sizeof valid);
        memset(m->descriptor + 8 * i, 0, 8);
        mp_cpu c = initial;
        CHECK(mp_cpu_run_mapped(&c, MP_GUESTARGS_BUDGET, handoff_fetch, read_data,
                                write_stack, m) == MP_CPU_EXIT);
        CHECK(c.x[0] == MP_GUESTARGS_BAD && !c.x[4] && c.sp == initial.sp);
    }
    memcpy(m->descriptor, valid, sizeof valid);
    mp_cpu stopped = initial;
    CHECK(mp_cpu_run_mapped(&stopped, MP_GUESTARGS_BUDGET, handoff_fetch, read_data,
                            NULL, m) == MP_CPU_FAULT);
    CHECK(stopped.pc == initial.pc + 0xc8 && stopped.sp == initial.sp && !stopped.x[4]);
    for (unsigned hook = 0; hook < 2; ++hook) {
        mp_cpu c = initial;
        m->fetched = m->blocks = m->words = 0;
        CHECK(mp_cpu_run_mapped_with_backend(&c, MP_GUESTARGS_BUDGET, handoff_fetch, read_data,
                                             write_stack, m, hook ? observe : NULL, m) == MP_CPU_EXIT);
        CHECK(m->fetched == 60 && c.pc == APP + 4 && c.sp == initial.sp && !c.x[30]);
        CHECK(c.x[0] == MP_GUESTARGS_OK && c.x[1] == initial.sp + 16 &&
              c.x[2] == initial.sp + 40 && c.x[3] == initial.sp + 48 && c.x[4] == 1);
        CHECK(!hook || m->blocks > 8);
    }
}

int main(int argc, char **argv) {
    memory m = {.header = {0xcf, 0xfa, 0xed, 0xfe}};
    m.header_size = sizeof m.header;
    m.stack_size = sizeof m.stack;
    m.code_size = mp_guestargs_text(NULL, 0);
    CHECK(m.code_size == 160 && !mp_guestargs_text(m.code, m.code_size - 1));
    for (size_t i = 0; i < sizeof m.code; ++i) CHECK(!m.code[i]);
    CHECK(mp_guestargs_text(m.code, sizeof m.code) == m.code_size);
    if (argc == 2 && !strcmp(argv[1], "--emit"))
        return fwrite(m.code, 1, m.code_size, stdout) == m.code_size ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--emit-handoff")) {
        m.code_size = mp_guestargs_handoff_text(m.code, sizeof m.code);
        return m.code_size && fwrite(m.code, 1, m.code_size, stdout) == m.code_size ? 0 : 1;
    }
    CHECK(argc == 1);
    const char *const args[] = {"mp-probe", "7", NULL};
    mp_startup_t start;
    CHECK(mp_startup_build(m.stack, m.stack_size, STACK, MP_GUESTARGS_HEADER,
                           args, NULL, NULL, &start));
    CHECK(start.sp == STACK + sizeof m.stack - 80);
    mp_cpu initial = {
        .pc = MP_GUESTARGS_ENTRY, .sp = start.sp,
        .x = {UINT64_MAX, UINT64_MAX - 1, UINT64_MAX - 2, UINT64_MAX - 3},
        .nzcv = 0xa0000000u, .tpidr_el0 = 0x9988
    };
    check_exit(&m, initial, MP_GUESTARGS_OK);
    /* Change every meaningful byte separately, including high halves of the
     * pointers, all three null slots and both string terminators. */
    for (size_t i = 0; i < 67; ++i) {
        uint8_t *byte = &m.stack[(size_t)(start.sp - STACK) + i];
        *byte ^= 1;
        check_exit(&m, initial, MP_GUESTARGS_BAD);
        *byte ^= 1;
    }
    for (size_t i = 0; i < 4; ++i) {
        m.header[i] ^= 1;
        check_exit(&m, initial, MP_GUESTARGS_BAD);
        m.header[i] ^= 1;
    }

    mp_cpu c = initial;
    c.sp += 8;
    CHECK(mp_cpu_run_mapped(&c, MP_GUESTARGS_BUDGET, fetch, read_data, NULL, &m) == MP_CPU_FAULT);
    CHECK(c.pc == initial.pc);
    c = initial;
    m.header_size = 3;
    CHECK(mp_cpu_run_mapped(&c, MP_GUESTARGS_BUDGET, fetch, read_data, NULL, &m) == MP_CPU_FAULT);
    CHECK(c.pc == initial.pc + 16);
    m.header_size = sizeof m.header;
    c = initial;
    m.stack_size = (size_t)(start.sp - STACK) + 66;
    CHECK(mp_cpu_run_mapped(&c, MP_GUESTARGS_BUDGET, fetch, read_data, NULL, &m) == MP_CPU_FAULT);
    CHECK(c.pc == initial.pc + 132);
    m.stack_size = sizeof m.stack;
    c = initial;
    CHECK(mp_cpu_run_mapped(&c, 37, fetch, read_data, NULL, &m) == MP_CPU_LIMIT);
    CHECK(mp_cpu_run_mapped(&c, 1, fetch, read_data, NULL, &m) == MP_CPU_EXIT);
    CHECK(c.x[0] == MP_GUESTARGS_OK && c.sp == start.sp);
    check_handoff(&m, initial);
    puts("PASS: guest stub called a synthetic constructor once, restored SP/X30 and entered the app");
    puts("PASS: SP-only first-loader probe, 71 malformed inputs, mapped faults and bounded resume");
    return 0;
}
