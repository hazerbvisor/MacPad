#include "mp_entry.h"

#include <string.h>

static int next_word(const uint8_t *stack, size_t size, size_t *cursor, uint64_t *value) {
    if (*cursor > size || size - *cursor < 8) return 0;
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i)
        v |= (uint64_t)stack[*cursor + i] << (8 * i);
    *cursor += 8;
    *value = v;
    return 1;
}

int mp_entry_decode(const uint8_t *stack, size_t size, uint64_t base,
                    uint64_t sp, uint64_t expected_header, mp_entry_t *out) {
    return !(sp & 15) && mp_entry_decode_kernel(stack, size, base, sp, expected_header, out);
}

int mp_entry_decode_kernel(const uint8_t *stack, size_t size, uint64_t base,
                           uint64_t sp, uint64_t expected_header, mp_entry_t *out) {
    if (!stack || !out || !base || (base & 15) || (sp & 7) ||
        size > MP_STARTUP_MAX_STACK || size > UINT64_MAX - base ||
        sp < base || sp - base < MP_STARTUP_HEADROOM || sp - base >= size ||
        !expected_header || (expected_header & 7) || expected_header > UINT64_MAX - 31 ||
        (expected_header < base + size && expected_header + 31 >= base))
        return 0;

    size_t cursor = (size_t)(sp - base);
    mp_entry_t frame = {.args = {.sp = sp}};
    uint64_t header;
    if (!next_word(stack, size, &cursor, &header) || header != expected_header ||
        !next_word(stack, size, &cursor, &frame.args.argc) ||
        !frame.args.argc || frame.args.argc > MP_STARTUP_MAX_VECTOR) return 0;

    /* Discover all three sentinels before allowing any pointer to designate
     * string storage. Check the full 64-bit argc slot, including its high half. */
    mp_entry_string_t *vectors[] = {frame.argv, frame.envp, frame.apple};
    uint64_t *starts[] = {&frame.args.argv, &frame.args.envp, &frame.args.apple};
    size_t counts[] = {0, 0, 0};
    for (size_t v = 0; v < 3; ++v) {
        *starts[v] = base + cursor;
        for (;;) {
            uint64_t address;
            if (!next_word(stack, size, &cursor, &address)) return 0;
            if (!address) break;
            if (counts[v] == MP_STARTUP_MAX_VECTOR) return 0;
            vectors[v][counts[v]++].address = address;
        }
        if (v == 0 && counts[v] != frame.args.argc) return 0;
    }
    frame.envc = counts[1];
    frame.applec = counts[2];

    /* XNU may put the path ahead of argv strings. Do not assume packed
     * order. Distinct entries in our private fixtures must not share even
     * a terminator: a missing NUL cannot borrow the next string's NUL. */
    const uint64_t payload = base + cursor;
    for (size_t v = 0; v < 3; ++v) {
        for (size_t i = 0; i < counts[v]; ++i) {
            mp_entry_string_t *s = &vectors[v][i];
            if (s->address < payload || s->address >= base + size) return 0;
            size_t at = (size_t)(s->address - base);
            size_t limit = size - at;
            if (limit > MP_STARTUP_MAX_STRING) limit = MP_STARTUP_MAX_STRING;
            const uint8_t *nul = memchr(stack + at, 0, limit);
            if (!nul) return 0;
            s->length = (size_t)(nul - (stack + at));
            if (!v && !i && !s->length) return 0;
            for (size_t w = 0; w <= v; ++w) {
                for (size_t j = 0; j < (w == v ? i : counts[w]); ++j) {
                    const mp_entry_string_t *prev = &vectors[w][j];
                    if (s->address <= prev->address + prev->length &&
                        prev->address <= s->address + s->length) return 0;
                }
            }
        }
    }
    *out = frame;
    return 1;
}
