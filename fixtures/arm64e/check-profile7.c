#include "mp_bootloader.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void deny(const uint8_t *data, size_t n) {
    mp_bl_chain_counts counts = {1, 2, 3, 4};
    assert(!mp_bootloader_count_arm64e(data, n, &counts));
    assert(!counts.pages && !counts.plain && !counts.authenticated && !counts.tagged);
}

int main(int argc, char *argv[]) {
    enum { PAGE = 16384, LIMIT = 8 * PAGE };
    static uint8_t data[LIMIT], original[LIMIT];
    mp_bl_report report;
    mp_bl_chain_counts counts;
    assert(argc == 2);
    FILE *file = fopen(argv[1], "rb");
    assert(file);
    size_t n = fread(data, 1, LIMIT, file);
    assert(n > 7 * PAGE && n < LIMIT && feof(file) && !ferror(file));
    assert(!fclose(file));
    memcpy(original, data, n);
    assert(mp_bootloader_path(argv[1], &report) && report.count == 1);
    assert(report.slices[0].raw_subtype == 0x80000002u && report.slices[0].filetype == 7);
    assert(!report.slices[0].arm64e_issues && report.slices[0].arm64e_starts == 5);
    assert(report.slices[0].blockers & MP_BL_UNPINNED);
    assert(mp_bootloader_count_arm64e(data, n, &counts));
    assert(!memcmp(original, data, n));
    assert(counts.pages == 5 && counts.plain == 3 && counts.authenticated == 2 && !counts.tagged);
    deny(data, n - 1);
    for (unsigned i = 1; i <= 5; i++) {
        uint8_t *word = data + i * PAGE;
        word[7] ^= 0x40; /* forbids binds */
        deny(data, n);
        memcpy(word, original + i * PAGE, 8);
    }
    puts("PASS: MacPad loader census found five pages, 3 plain + 2 authenticated slots");
    return 0;
}
