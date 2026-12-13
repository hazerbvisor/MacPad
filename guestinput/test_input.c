#include "mp_input.h"
#include "../guestdata/mp_guestdata.h"
#include "../jitreplay/mp_replay.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "guestinput line %d: %s\n", __LINE__, #e); exit(1); \
} } while (0)

static int take(void *ctx, uint64_t addr, const uint8_t *src, size_t n) {
    CHECK(!addr && n == MP_INPUT_BYTES);
    memcpy(ctx, src, n);
    return 1;
}

static void expect(mp_input *q, uint64_t seq, unsigned x, unsigned y,
                   unsigned kind, unsigned button, unsigned held) {
    uint8_t p[MP_INPUT_BYTES];
    CHECK(mp_input_copy(q, 0, take, p) == MP_INPUT_OK);
    for (unsigned i = 0; i < 8; ++i) CHECK(p[i] == (uint8_t)(seq >> (8 * i)));
    CHECK(p[8] + 256u * p[9] == x && p[10] + 256u * p[11] == y);
    CHECK(p[12] == kind && p[13] == button && p[14] == held && p[15] == 0);
}

static int refuse(void *ctx, uint64_t addr, const uint8_t *src, size_t n) {
    CHECK(!addr && n == MP_INPUT_BYTES && src[12] == MP_INPUT_MOVE);
    CHECK(mp_input_move(ctx, 1, 1) == MP_INPUT_BUSY);
    CHECK(mp_input_button(ctx, 1, 1) == MP_INPUT_BUSY);
    CHECK(mp_input_focus(ctx, 0) == MP_INPUT_BUSY);
    CHECK(mp_input_copy(ctx, 0, refuse, ctx) == MP_INPUT_BUSY);
    return 2; /* Only exactly one commits. */
}

static void test_protocol(void) {
    mp_input q;
    mp_input_init(&q);
    CHECK(mp_input_copy(&q, 0, take, NULL) == MP_INPUT_EMPTY);
    CHECK(mp_input_move(NULL, 0, 1) == MP_INPUT_INVALID);
    CHECK(mp_input_move(&q, -INFINITY, 0) == MP_INPUT_INVALID);
    CHECK(mp_input_move(&q, 1, NAN) == MP_INPUT_INVALID);
    CHECK(mp_input_focus(&q, 2) == MP_INPUT_INVALID);
    CHECK(mp_input_button(&q, 0, 1) == MP_INPUT_INVALID);
    CHECK(mp_input_button(&q, 6, 1) == MP_INPUT_INVALID);
    CHECK(mp_input_button(&q, 1, 2) == MP_INPUT_INVALID);
    CHECK(mp_input_button(&q, 1, 0) == MP_INPUT_INVALID);
    CHECK(mp_input_move(&q, 0, 0) == MP_INPUT_OK);
    CHECK(mp_input_move(&q, -1, 4) == MP_INPUT_OK);
    CHECK(mp_input_copy(&q, 0, NULL, NULL) == MP_INPUT_INVALID);
    CHECK(mp_input_copy(&q, UINT64_MAX - 14, take, NULL) == MP_INPUT_INVALID);
    CHECK(mp_input_copy(&q, 0, refuse, &q) == MP_INPUT_UNMAPPED);
    CHECK(mp_input_button(&q, 5, 1) == MP_INPUT_OK);
    CHECK(mp_input_button(&q, 5, 1) == MP_INPUT_INVALID);
    CHECK(mp_input_move(&q, 0.5, 0.25) == MP_INPUT_OK);
    CHECK(mp_input_move(&q, 0.5, 0.75) == MP_INPUT_OK);
    expect(&q, 2, 0, 65535, MP_INPUT_MOVE, 0, 0);
    expect(&q, 3, 0, 65535, MP_INPUT_DOWN, 5, 16);
    expect(&q, 5, 32768, 49151, MP_INPUT_MOVE, 0, 16);

    /* The press has already reached the guest. A full backlog with its
       matching release pending must still turn into a single CANCEL. */
    CHECK(mp_input_button(&q, 5, 0) == MP_INPUT_OK);
    for (unsigned i = 0; i < 15; ++i) {
        CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_OK);
        CHECK(mp_input_button(&q, 1, 0) == MP_INPUT_OK);
    }
    CHECK(mp_input_move(&q, 0, 1) == MP_INPUT_OK);
    CHECK(q.count == MP_INPUT_CAPACITY);
    CHECK(mp_input_focus(&q, 0) == MP_INPUT_OK);
    CHECK(mp_input_focus(&q, 0) == MP_INPUT_OK);
    CHECK(mp_input_move(&q, 1, 0) == MP_INPUT_UNFOCUSED);
    CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_UNFOCUSED);
    CHECK(mp_input_focus(&q, 1) == MP_INPUT_OK);
    CHECK(mp_input_button(&q, 5, 1) == MP_INPUT_OK);
    expect(&q, 38, 0, 65535, MP_INPUT_CANCEL, 0, 0);
    expect(&q, 39, 0, 65535, MP_INPUT_DOWN, 5, 16);
    CHECK(mp_input_focus(&q, 0) == MP_INPUT_OK);
    expect(&q, 40, 0, 65535, MP_INPUT_CANCEL, 0, 0);

    mp_input_init(&q);
    q.sequence = UINT64_MAX - 3; /* White-box near-exhaustion setup. */
    CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_OK);
    CHECK(mp_input_move(&q, 1, 1) == MP_INPUT_EXHAUSTED);
    CHECK(mp_input_button(&q, 1, 0) == MP_INPUT_OK);
    expect(&q, UINT64_MAX - 2, 0, 0, MP_INPUT_DOWN, 1, 1);
    expect(&q, UINT64_MAX - 1, 0, 0, MP_INPUT_UP, 1, 0);
    CHECK(mp_input_focus(&q, 0) == MP_INPUT_OK);
    CHECK(mp_input_focus(&q, 1) == MP_INPUT_EXHAUSTED);
    expect(&q, UINT64_MAX, 0, 0, MP_INPUT_CANCEL, 0, 0);
}

static void test_pressure(void) {
    mp_input q;
    mp_input_init(&q);
    uint64_t seq = 0;
    for (unsigned pass = 0; pass < 33; ++pass) {
        for (unsigned i = 0; i < 22; ++i)
            CHECK(mp_input_button(&q, 1, !(i & 1)) == MP_INPUT_OK);
        for (unsigned i = 1; i <= 5; ++i)
            CHECK(mp_input_button(&q, i, 1) == MP_INPUT_OK);
        CHECK(mp_input_move(&q, 1, 1) == MP_INPUT_FULL);
        for (unsigned i = 5; i; --i)
            CHECK(mp_input_button(&q, i, 0) == MP_INPUT_OK);
        CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_FULL);
        for (unsigned i = 0; i < 22; ++i)
            expect(&q, ++seq, 0, 0, (i & 1) ? MP_INPUT_UP : MP_INPUT_DOWN, 1, !(i & 1));
        for (unsigned i = 1; i <= 5; ++i)
            expect(&q, ++seq, 0, 0, MP_INPUT_DOWN, i, (1u << i) - 1);
        for (unsigned i = 5; i; --i)
            expect(&q, ++seq, 0, 0, MP_INPUT_UP, i, (1u << (i - 1)) - 1);
    }
    CHECK(seq == 1056 && mp_input_copy(&q, 0, take, NULL) == MP_INPUT_EMPTY);
}

static int put(void *ctx, uint64_t a, const uint8_t *src, size_t n) {
    return mp_guestdata_write(ctx, a, src, n) == MP_GUESTDATA_OK;
}

static int get(void *ctx, uint64_t a, uint8_t *dst, size_t n) {
    return mp_guestdata_read(ctx, a, dst, n) == MP_GUESTDATA_OK;
}

static int fetch(void *ctx, uint64_t a, uint8_t *dst, size_t n) {
    return mp_guestdata_fetch(ctx, a, dst, n) == MP_GUESTDATA_OK;
}

#ifdef MP_INPUT_REPLAY_DOUBLE
void mp_replay_leaf_0(mp_cpu *c) { c->x[5] = (uint32_t)(c->x[2] + c->x[3]); }
#endif

static void test_guest_read(void) {
    const uint8_t code[] = {
        0x01,0x00,0x40,0xf9, /* ldr x1,[x0] */
        0x02,0x10,0x40,0x79, /* ldrh w2,[x0,#8] */
        0x03,0x14,0x40,0x79, /* ldrh w3,[x0,#10] */
        0x04,0x38,0x40,0x39, /* ldrb w4,[x0,#14] */
        0x45,0x00,0x03,0x0b, /* add w5,w2,w3 */
        0xc0,0x03,0x5f,0xd6  /* ret */
    };
    mp_guestdata_t mem;
    mp_guestdata_init(&mem);
    CHECK(mp_guestdata_add(&mem, 0x1000, sizeof code, MP_GUESTDATA_RX, code) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&mem, 0x2000, MP_INPUT_BYTES, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    mp_input q;
    mp_input_init(&q);
    CHECK(mp_input_move(&q, 1.5, 0.5) == MP_INPUT_OK);
    CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_OK);
    CHECK(mp_input_copy(&q, 0x1000, put, &mem) == MP_INPUT_UNMAPPED);
    CHECK(mp_input_copy(&q, 0x2001, put, &mem) == MP_INPUT_UNMAPPED);
    for (unsigned i = 1; i <= 2; ++i) {
        CHECK(mp_input_copy(&q, 0x2000, put, &mem) == MP_INPUT_OK);
        mp_cpu cpu = {.x = {0x2000}, .pc = 0x1000};
        mp_cpu reference = cpu;
        mp_replay_stats stats = {0};
        CHECK(mp_cpu_run_mapped(&reference, 6, fetch, get, NULL, &mem) == MP_CPU_EXIT);
        CHECK(mp_cpu_run_mapped_with_backend(&cpu, 6, fetch, get, NULL, &mem,
                                              mp_replay_backend, &stats) == MP_CPU_EXIT);
        CHECK(stats.accepted == 1 && !stats.declined);
        CHECK(cpu.x[1] == i && cpu.x[2] == 65535 && cpu.x[3] == 32768);
        CHECK(cpu.x[4] == i - 1 && cpu.x[5] == 98303 && cpu.pc == 0x1014);
        CHECK(!memcmp(cpu.x, reference.x, sizeof cpu.x) && reference.pc == cpu.pc);
    }
}

int main(void) {
    test_protocol();
    test_pressure();
    test_guest_read();
#ifdef MP_INPUT_REPLAY_DOUBLE
    puts("guestinput: queue and mapped guest reads passed (C replay double)");
#else
    puts("guestinput: queue and mapped guest reads passed (linked ARM64 replay)");
#endif
    return 0;
}
