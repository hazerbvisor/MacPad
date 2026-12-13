#include "mp_startup.h"

#include <stdlib.h>
#include <string.h>

/* Serialize the guest ABI independently of host pointer width and byte order. */
static void put_word(uint8_t *dst, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        dst[i] = (uint8_t)(value >> (8 * i));
}

int mp_startup_build(uint8_t *stack, size_t size, uint64_t base,
                     uint64_t mach_header, const char *const argv[],
                     const char *const envp[], const char *const apple[],
                     mp_startup_t *out) {
    if (!stack || !out || !base || (base & 15) ||
        size < MP_STARTUP_HEADROOM || size > MP_STARTUP_MAX_STACK ||
        size > UINT64_MAX - base || !mach_header || (mach_header & 7) ||
        mach_header > UINT64_MAX - 31 || !argv || !argv[0] || !argv[0][0])
        return 0;
    /* A mach_header_64 occupies 32 bytes outside the private stack. */
    if (mach_header < base + size && mach_header + 31 >= base) return 0;

    const char *const *vectors[] = {argv, envp, apple};
    size_t count[3] = {0};
    size_t lengths[3][MP_STARTUP_MAX_VECTOR];
    size_t words = 2 + 3; /* header, argc and three vector terminators */
    size_t strings = 0;
    for (size_t v = 0; v < 3; ++v) {
        if (!vectors[v]) continue;
        while (vectors[v][count[v]]) {
            if (count[v] == MP_STARTUP_MAX_VECTOR) return 0;
            const char *s = vectors[v][count[v]];
            size_t len = 0;
            while (len < MP_STARTUP_MAX_STRING && s[len]) ++len;
            if (len == MP_STARTUP_MAX_STRING) return 0;
            lengths[v][count[v]++] = len + 1;
            strings += len + 1;
            ++words;
        }
    }

    /* At most 3*32 strings of 256 bytes and 101 words. Subtract only
     * after checking capacity, then align SP down inside the stack. */
    const size_t used = words * 8 + strings;
    if (used > size - MP_STARTUP_HEADROOM) return 0;
    const size_t start = (size - used) & ~(size_t)15;
    uint8_t *tmp = calloc(1, size);
    if (!tmp) return 0;
    mp_startup_t result = {.sp = base + start, .argc = count[0]};
    uint64_t *addresses[] = {&result.argv, &result.envp, &result.apple};
    size_t cursor = start + 16;
    size_t payload = start + words * 8;
    put_word(tmp + start, mach_header);
    put_word(tmp + start + 8, result.argc);
    for (size_t v = 0; v < 3; ++v) {
        *addresses[v] = base + cursor;
        for (size_t i = 0; i < count[v]; ++i) {
            put_word(tmp + cursor, base + payload);
            cursor += 8;
            memcpy(tmp + payload, vectors[v][i], lengths[v][i]);
            payload += lengths[v][i];
        }
        cursor += 8; /* zero sentinel from calloc */
    }
    memcpy(stack, tmp, size);
    free(tmp);
    *out = result;
    return 1;
}
