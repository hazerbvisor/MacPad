#include "mp_jitcache.h"
#include "../cpu/mp_cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); \
} } while (0)

static void match(mp_jitcache_t *cache, uint32_t mode, const uint8_t *input, size_t n) {
    uint8_t expected[MP_JITCACHE_MAX_OUTPUT];
    size_t size = mp_cpu_emit_arm64(input, n, expected, sizeof expected);
    const uint8_t *output = NULL;
    CHECK(size && mp_jitcache_get(cache, mode, input, n, &output) == size);
    CHECK(output && !memcmp(output, expected, size));
}

static void reject(mp_jitcache_t *cache, const uint8_t *input, size_t n) {
    const uint8_t *output = input;
    CHECK(!mp_jitcache_get(cache, 0, input, n, &output) && output == NULL);
}

static void collisions(void) {
    /* These ADDs, an unsupported STR and mode tags 0/8 share a slot:
     * each differing byte is equal modulo eight. */
    uint8_t add[] = {0, 0, 0, 0x91};
    const uint8_t copy[] = {0, 0, 0, 0x91};
    const uint8_t store[] = {0, 0, 0, 0xf9};
    mp_jitcache_t c;
    mp_jitcache_init(&c);
    match(&c, 0, add, 4);
    add[1] = 8;
    match(&c, 0, copy, 4); /* Original key not borrowed. */
    CHECK(c.hits == 1 && c.misses == 1);
    match(&c, 0, add, 4);
    CHECK(c.misses == 2 && c.evictions == 1);
    reject(&c, store, 4);
    match(&c, 0, add, 4);
    CHECK(c.hits == 2 && c.evictions == 1 && c.rejected == 1);
    match(&c, 8, add, 4);
    CHECK(c.hits == 2 && c.misses == 3 && c.evictions == 2);
    mp_jitcache_invalidate(&c);
    CHECK(c.epoch == 2 && c.invalidations == 1);
    match(&c, 8, add, 4);
    CHECK(c.misses == 4 && c.evictions == 2);
    c.epoch = UINT64_MAX;
    c.invalidations = c.hits = c.misses = c.evictions = c.rejected = UINT64_MAX;
    mp_jitcache_invalidate(&c);
    CHECK(c.epoch == 1 && c.invalidations == UINT64_MAX);
    match(&c, 8, add, 4);
    match(&c, 8, add, 4);
    match(&c, 0, add, 4);
    reject(&c, store, 4);
    CHECK(c.misses == UINT64_MAX && c.hits == UINT64_MAX &&
          c.evictions == UINT64_MAX && c.rejected == UINT64_MAX);
}

static void limits(void) {
    mp_jitcache_t c;
    mp_jitcache_init(&c);
    const uint8_t word[4] = {0x20, 0, 2, 0x8b}; /* add x0,x1,x2 */
    uint8_t input[MP_JITCACHE_MAX_INPUT];
    for (size_t off = 0; off < sizeof input; off += 4) memcpy(input + off, word, 4);
    match(&c, 1, input, sizeof input);
    match(&c, 1, input, sizeof input);
    match(&c, 1, input, 4);
    CHECK(c.hits == 1 && c.misses == 2);
    reject(NULL, input, 4);
    reject(&c, NULL, 4);
    reject(&c, input, 0);
    reject(&c, input, 3);
    reject(&c, input, sizeof input + 4);
    reject(&c, input, SIZE_MAX);
    CHECK(!mp_jitcache_get(&c, 0, input, 4, NULL));
    const uint8_t control[] = {0x20, 0, 2, 0x8b, 0, 0x10, 0, 0xd4}; /* SVC */
    reject(&c, control, sizeof control);
    CHECK(c.rejected == 7 && c.misses == 2);
    mp_jitcache_init(&c);
    CHECK(!c.hits && !c.misses && !c.evictions && c.epoch == 1);
}

/* Exercise the real dispatcher's block grouping without claiming to run
 * generated machine code. Always decline so the interpreter owns execution. */
static int observe(void *context, mp_cpu *state, const uint8_t *text, size_t size) {
    (void)state;
    match(context, 0, text, size);
    return 0;
}

static void dispatcher(void) {
    mp_jitcache_t c;
    mp_jitcache_init(&c);
    const uint8_t program[] = {
        0x00, 0x04, 0x00, 0x91, /* add x0, x0, #1 */
        0xc0, 0x03, 0x5f, 0xd6  /* ret */
    };
    mp_cpu cpu = {0};
    for (unsigned i = 0; i < 2; ++i) {
        cpu.pc = 0x1000;
        CHECK(mp_cpu_run_with_backend(&cpu, program, sizeof program, 0x1000, 2,
                                      observe, &c) == MP_CPU_EXIT);
    }
    CHECK(c.hits == 1 && c.misses == 1 && cpu.x[0] == 2 && cpu.pc == 0x1004);
}

int main(void) {
    collisions();
    limits();
    dispatcher();
    puts("jitcache: exact keys, invalidation, bounds and interpreter fallback passed");
    return 0;
}
