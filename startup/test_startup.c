#include "mp_startup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); \
} } while (0)

#define BASE UINT64_C(0x7fff00000000)
#define HEADER UINT64_C(0x100000000)
static const char *const args[] = {"mp-probe", "7", NULL};
static uint8_t stack[MP_STARTUP_MAX_STACK + 1];

static uint64_t word(uint64_t va) {
    CHECK(va >= BASE && va - BASE <= MP_STARTUP_MAX_STACK - 8);
    const uint8_t *p = stack + (size_t)(va - BASE);
    uint64_t value = 0;
    for (size_t i = 0; i < 8; ++i)
        value |= (uint64_t)p[i] << (8 * i);
    return value;
}

static void check_layout(void) {
    const char *const env[] = {"LANG=C", "X=", NULL};
    const char *const apple[] = {"executable_path=/mp-probe", NULL};
    const char *const *vectors[] = {args, env, apple};
    mp_startup_t result;
    memset(stack, 0xa5, sizeof stack);
    CHECK(mp_startup_build(stack, 4096, BASE, HEADER, args, env, apple, &result));
    CHECK((result.sp & 15) == 0 && result.sp >= BASE + MP_STARTUP_HEADROOM);
    CHECK(word(result.sp) == HEADER && word(result.sp + 8) == 2);
    CHECK(result.argc == 2 && result.argv == result.sp + 16);
    CHECK(result.envp == result.argv + 24 && result.apple == result.envp + 24);
    const uint64_t addresses[] = {result.argv, result.envp, result.apple};
    uint64_t payload = result.apple + 16;
    for (size_t v = 0; v < 3; ++v) {
        uint64_t cursor = addresses[v];
        for (size_t i = 0; vectors[v][i]; ++i) {
            const size_t bytes = strlen(vectors[v][i]) + 1;
            CHECK(word(cursor) == payload && payload + bytes <= BASE + 4096);
            CHECK(!memcmp(stack + (size_t)(payload - BASE), vectors[v][i], bytes));
            payload += bytes;
            cursor += 8;
        }
        CHECK(word(cursor) == 0);
    }
    CHECK(BASE + 4096 - payload < 16);
    for (size_t i = 0; i < (size_t)(result.sp - BASE); ++i)
        CHECK(stack[i] == 0);
    CHECK(stack[4096] == 0xa5);
    CHECK(mp_startup_build(stack, 4096, BASE, HEADER, args, NULL, NULL, &result));
    CHECK(result.sp == BASE + 4096 - 80);
    CHECK(word(result.envp) == 0 && word(result.apple) == 0);
    CHECK(word(result.argv) == result.sp + 56);
    CHECK(word(result.argv + 8) == result.sp + 65);
    CHECK(word(result.argv + 16) == 0);
    CHECK(stack[(size_t)(word(result.argv + 8) - BASE)] == '7');
    /* An unaligned exclusive end still yields an aligned SP. */
    CHECK(mp_startup_build(stack, 4095, BASE, HEADER, args, NULL, NULL, &result));
    CHECK((result.sp & 15) == 0);
    /* 56 bytes of slots, 11 bytes of strings, 256 bytes of call space. */
    CHECK(mp_startup_build(stack, 323, BASE, HEADER, args, NULL, NULL, &result));
    CHECK(result.sp == BASE + 256);
}

static void check_bounds(void) {
    mp_startup_t result;
    char string[MP_STARTUP_MAX_STRING];
    memset(string, 'a', sizeof string);
    string[sizeof string - 1] = 0;
    const char *many[MP_STARTUP_MAX_VECTOR + 1];
    for (size_t i = 0; i < MP_STARTUP_MAX_VECTOR; ++i) many[i] = string;
    many[MP_STARTUP_MAX_VECTOR] = NULL;
    CHECK(mp_startup_build(stack, MP_STARTUP_MAX_STACK, BASE, HEADER,
                           many, many, many, &result));
    CHECK(result.argc == MP_STARTUP_MAX_VECTOR);
    CHECK(word(result.apple + 8 * MP_STARTUP_MAX_VECTOR) == 0);
    CHECK(stack[MP_STARTUP_MAX_STACK] == 0xa5);
    string[sizeof string - 1] = 'x'; /* Deliberately missing terminator. */
    const char *bad[] = {"OK", string, NULL};
    const char *none[] = {NULL};
    const char *empty[] = {"", NULL};
    for (size_t i = 0; i <= MP_STARTUP_MAX_VECTOR; ++i) many[i] = "s";
    memset(stack, 0x5a, sizeof stack);
    mp_startup_t before;
    memset(&before, 0xc3, sizeof before);
    memcpy(&result, &before, sizeof result);

#define REFUSE(...) do { \
    CHECK(!mp_startup_build(__VA_ARGS__)); \
    CHECK(!memcmp(&result, &before, sizeof result)); \
    for (size_t k = 0; k < sizeof stack; ++k) CHECK(stack[k] == 0x5a); \
} while (0)
    REFUSE(NULL, 4096, BASE, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER, args, NULL, NULL, NULL);
    REFUSE(stack, 0, BASE, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 322, BASE, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, MP_STARTUP_MAX_STACK + 1, BASE, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, SIZE_MAX, BASE, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 4096, 0, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE + 1, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 4096, UINT64_MAX - 4095, HEADER, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, 0, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER + 1, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, UINT64_MAX - 7, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, BASE - 8, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, BASE + 8, args, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER, NULL, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER, none, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER, empty, NULL, NULL, &result);
    REFUSE(stack, 4096, BASE, HEADER, args, NULL, bad, &result);
    REFUSE(stack, 4096, BASE, HEADER, args, many, NULL, &result);
#undef REFUSE
}

int main(void) {
    check_layout();
    check_bounds();
    puts("startup: ARM64 vectors, alignment, bounded inputs and atomic rejection passed");
    return 0;
}
