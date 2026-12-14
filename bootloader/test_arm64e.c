#include "mp_bootloader_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put(uint8_t *dst, uint64_t value) {
    for (unsigned i = 0; i < 8; i++) dst[i] = (uint8_t)(value >> (8 * i));
}

static void deny(const uint8_t *data, size_t n) {
    mp_bl_chain_counts result = {1, 2, 3, 4};
    assert(!mp_bootloader_count_arm64e(data, n, &result));
    assert(!result.pages && !result.plain && !result.authenticated && !result.tagged);
}

typedef struct { const uint8_t *data; unsigned calls; int decision; } probe;

static int filter(const mp_bl_slice *s, const uint8_t *file, void *context) {
    probe *p = context;
    ++p->calls;
    assert(p->data == file && !s->arm64e_issues && s->arm64e_starts == 5);
    return p->decision;
}

static void filtered(const uint8_t *data, size_t n, int decision, unsigned calls, int ok) {
    probe p = {data, 0, decision};
    mp_bl_chain_counts out = {1, 2, 3, 4};
    assert(mp_bl_count_arm64e_if(data, n, &out, filter, &p) == ok);
    assert(p.calls == calls);
    if (ok) assert(out.pages == 5 && out.authenticated == 5 && out.plain == 5 && out.tagged == 1);
    else assert(!out.pages && !out.plain && !out.authenticated && !out.tagged);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    enum { PAGE = 16384, BYTES = 8 * PAGE };
    uint8_t *bytes = malloc(BYTES), *saved = malloc(BYTES);
    FILE *input = fopen(argv[1], "rb");
    assert(bytes && saved && input && fread(bytes, 1, BYTES, input) == BYTES);
    assert(!fclose(input));
    mp_bl_report report;
    assert(mp_bootloader_path(argv[1], &report) && report.count == 1);
    assert(report.slices[0].arm64e_issues == 0 && report.slices[0].arm64e_starts == 5);
    assert(report.slices[0].blockers & MP_BL_ARM64E);
    memcpy(saved, bytes, BYTES);
    mp_bl_chain_counts out;
    assert(mp_bootloader_count_arm64e(bytes, BYTES, &out));
    assert(out.pages == 5 && out.authenticated == 5 && out.plain == 5 && out.tagged == 1);
    assert(!memcmp(bytes, saved, BYTES));
    assert(!mp_bootloader_count_arm64e(bytes, BYTES, NULL));
    deny(NULL, 0);
    deny(bytes, BYTES - 1);
    filtered(bytes, BYTES - 1, 1, 0, 0); /* malformed: no policy call */
    filtered(bytes, BYTES, -1, 1, 0);
    filtered(bytes, BYTES,  0, 1, 0);
    filtered(bytes, BYTES,  1, 1, 1);
    filtered(bytes, BYTES,  2, 1, 0);
    for (unsigned page = 1; page <= 5; ++page) {
        uint8_t *first = bytes + PAGE * page + 8;
        for (unsigned j = 0; j < 2; ++j) {
            first[8 * j + 7] ^= 0x40; /* bind is forbidden, even with auth set */
            deny(bytes, BYTES);
            filtered(bytes, BYTES, 1, 1, 0); /* the predicate cannot skip the walk */
            memcpy(bytes, saved, BYTES);
        }
        put(first, UINT64_C(2047) << 51); /* next would move into next page */
        deny(bytes, BYTES);
        put(first, 6 * PAGE); /* declared SG_NORELOC */
        deny(bytes, BYTES);
        put(first, UINT64_C(0x8000000000000000) | (7 * PAGE)); /* RO linkedit */
        deny(bytes, BYTES);
        memcpy(bytes, saved, BYTES);
    }
    free(saved);
    free(bytes);
    puts("PASS: local-only USERLAND24 chain census, bind and out-of-range rejection");
    return 0;
}
