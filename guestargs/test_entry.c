#include "mp_entry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "entry:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define BASE UINT64_C(0x700000000)
#define HEADER UINT64_C(0x100000000)

static const char *const args[] = {"mp-probe", "7", NULL};
static const char *const env[] = {"LANG=C", NULL};
static const char *const apple[] = {"executable_path=/mp-probe", NULL};

static void word(uint8_t *p, uint64_t v) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static void refuse(const uint8_t *stack, size_t size, uint64_t base, uint64_t sp, uint64_t header) {
    mp_entry_t dst;
    uint8_t old[sizeof dst];
    memset(&dst, 0x5a, sizeof dst);
    memcpy(old, &dst, sizeof dst);
    CHECK(!mp_entry_decode(stack, size, base, sp, header, &dst));
    CHECK(!memcmp(&dst, old, sizeof dst));
}

static void roundtrip(size_t size, uint64_t base, const char *const argv[],
                      const char *const envp[], const char *const applev[]) {
    static uint8_t stack[MP_STARTUP_MAX_STACK];
    mp_startup_t s;
    mp_entry_t f;
    CHECK(mp_startup_build(stack, size, base, HEADER, argv, envp, applev, &s));
    CHECK(mp_entry_decode(stack, size, base, s.sp, HEADER, &f));
    CHECK(f.args.sp == s.sp && f.args.argc == s.argc && f.args.argv == s.argv &&
          f.args.envp == s.envp && f.args.apple == s.apple);
    const char *const *src[] = {argv, envp, applev};
    const mp_entry_string_t *vectors[] = {f.argv, f.envp, f.apple};
    const size_t counts[] = {(size_t)f.args.argc, f.envc, f.applec};
    for (size_t v = 0; v < 3; ++v) {
        size_t i = 0;
        for (; src[v] && src[v][i]; ++i) {
            CHECK(i < counts[v]);
            const mp_entry_string_t *item = &vectors[v][i];
            CHECK(item->length == strlen(src[v][i]));
            CHECK(item->address >= base && item->address - base < size &&
                  item->length < size - (item->address - base));
            CHECK(!memcmp(stack + (size_t)(item->address - base), src[v][i], item->length + 1));
        }
        CHECK(i == counts[v]);
        for (; i < MP_STARTUP_MAX_VECTOR; ++i)
            CHECK(vectors[v][i].address == 0 && vectors[v][i].length == 0);
    }
}

static void hand_packed(void) {
    /* Independent of mp_startup_build: path area before argv, gaps, and an
     * intentionally unaligned host buffer. The last NUL is the last byte. */
    enum { HEAD = MP_STARTUP_HEADROOM, SIZE = HEAD + 127 };
    uint8_t backing[SIZE + 1], *stack = backing + 1, *p = stack + HEAD;
    const uint64_t sp = BASE + HEAD;
    const uint64_t words[] = {HEADER, 2, sp+100, sp+125, 0, sp+112, 0, sp+72, 0};
    memset(backing, 0xa5, sizeof backing);
    for (size_t i = 0; i < sizeof words / sizeof words[0]; ++i) word(p + 8*i, words[i]);
    memcpy(p + 72, apple[0], strlen(apple[0]) + 1);
    memcpy(p + 100, args[0], strlen(args[0]) + 1);
    memcpy(p + 112, env[0], strlen(env[0]) + 1);
    memcpy(p + 125, args[1], strlen(args[1]) + 1);
    mp_entry_t f;
    CHECK(mp_entry_decode(stack, SIZE, BASE, sp, HEADER, &f));
    CHECK(f.args.sp == sp && f.args.argc == 2 && f.args.argv == sp+16 &&
          f.args.envp == sp+40 && f.args.apple == sp+56 && f.envc == 1 && f.applec == 1);
    CHECK(f.argv[0].length == 8 && f.argv[1].length == 1 && f.envp[0].length == 6 &&
          f.apple[0].address == sp+72 && f.apple[0].length == strlen(apple[0]));

    for (size_t size = 0; size < SIZE; ++size) refuse(stack, size, BASE, sp, HEADER);
    refuse(NULL, SIZE, BASE, sp, HEADER);
    CHECK(!mp_entry_decode(stack, SIZE, BASE, sp, HEADER, NULL));
    refuse(stack, SIZE_MAX, BASE, sp, HEADER);
    refuse(stack, SIZE, 0, sp, HEADER);
    refuse(stack, SIZE, BASE+1, sp, HEADER);
    refuse(stack, SIZE, UINT64_MAX-319, UINT64_MAX-63, HEADER);
    refuse(stack, SIZE, BASE, sp+8, HEADER);
    refuse(stack, SIZE, BASE, BASE-16, HEADER);
    refuse(stack, SIZE, BASE, sp-16, HEADER);
    refuse(stack, SIZE, BASE, UINT64_MAX-15, HEADER);
    refuse(stack, SIZE, BASE, sp, HEADER+8);

    const uint64_t invalid_headers[] = {0, HEADER+1, UINT64_MAX-7, BASE-24, sp+16};
    for (size_t i = 0; i < sizeof invalid_headers / sizeof invalid_headers[0]; ++i) {
        word(p, invalid_headers[i]);
        refuse(stack, SIZE, BASE, sp, invalid_headers[i]);
    }
    word(p, HEADER);
    const uint64_t bad_counts[] = {0, 1, 3, 33, UINT64_C(0x100000002), UINT64_MAX};
    for (size_t i = 0; i < sizeof bad_counts / sizeof bad_counts[0]; ++i) {
        word(p + 8, bad_counts[i]);
        refuse(stack, SIZE, BASE, sp, HEADER);
    }
    word(p + 8, 2);

    /* Replace each vector terminator by a non-NULL word. */
    const size_t sentinels[] = {32, 48, 64};
    for (size_t i = 0; i < 3; ++i) {
        word(p + sentinels[i], sp+112);
        refuse(stack, SIZE, BASE, sp, HEADER);
        word(p + sentinels[i], 0);
    }
    const size_t indexes[] = {2, 3, 5, 7};
    const uint64_t bad_ptrs[] = {BASE-1, sp-1, sp, sp+71, BASE+SIZE, UINT64_MAX};
    for (size_t i = 0; i < 4; ++i) {
        size_t index = indexes[i];
        for (size_t j = 0; j < sizeof bad_ptrs / sizeof bad_ptrs[0]; ++j) {
            word(p + 8*index, bad_ptrs[j]);
            refuse(stack, SIZE, BASE, sp, HEADER);
        }
        word(p + 8*index, words[index]);
    }

    /* No exact alias, interior alias, empty program name, borrowed NUL. */
    word(p + 24, sp+100);
    refuse(stack, SIZE, BASE, sp, HEADER);
    word(p + 24, sp+101);
    refuse(stack, SIZE, BASE, sp, HEADER);
    word(p + 24, sp+108);
    refuse(stack, SIZE, BASE, sp, HEADER);
    word(p + 24, sp+125);
    p[100] = 0;
    refuse(stack, SIZE, BASE, sp, HEADER);
    p[100] = 'm';
    p[108] = 'x';
    refuse(stack, SIZE, BASE, sp, HEADER);
    p[108] = 0;
    CHECK(mp_entry_decode(stack, SIZE, BASE, sp, HEADER, &f));
}

static void limits(void) {
    char full[MP_STARTUP_MAX_STRING];
    const char *many[MP_STARTUP_MAX_VECTOR + 1];
    memset(full, 'v', sizeof full);
    full[sizeof full - 1] = 0;
    for (size_t i = 0; i < MP_STARTUP_MAX_VECTOR; ++i) many[i] = full;
    many[MP_STARTUP_MAX_VECTOR] = NULL;
    roundtrip(MP_STARTUP_MAX_STACK, BASE, many, many, many);

    static uint8_t stack[MP_STARTUP_MAX_STACK];
    mp_startup_t s;
    CHECK(mp_startup_build(stack, sizeof stack, BASE, HEADER, many, many, many, &s));
    mp_entry_t f;
    CHECK(mp_entry_decode(stack, sizeof stack, BASE, s.sp, HEADER, &f));
    const mp_entry_string_t *vectors[] = {f.argv, f.envp, f.apple};
    const uint64_t starts[] = {s.argv, s.envp, s.apple};
    for (size_t i = 0; i < 3; ++i) {
        uint8_t *last = stack + (size_t)(vectors[i][0].address - BASE) + sizeof full - 1;
        *last = 'x';
        refuse(stack, sizeof stack, BASE, s.sp, HEADER);
        *last = 0;
        uint8_t *sentinel = stack + (size_t)(starts[i] - BASE) + 8*MP_STARTUP_MAX_VECTOR;
        word(sentinel, vectors[i][0].address);
        refuse(stack, sizeof stack, BASE, s.sp, HEADER);
        word(sentinel, 0);
    }
    CHECK(mp_entry_decode(stack, sizeof stack, BASE, s.sp, HEADER, &f));
}

int main(void) {
    const char *const extra[] = {"test", "", "repeated", "repeated", NULL};
    roundtrip(8192, BASE, args, env, apple);
    roundtrip(323, BASE, args, NULL, NULL);
    roundtrip(4095, UINT64_MAX-4095, extra, NULL, apple);
    roundtrip(4096, BASE, extra, env, NULL);
    hand_packed();
    limits();
    puts("PASS: KernelArgs snapshot, path-first layout, 383 truncations, bounded vectors and atomic refusal");
    return 0;
}
