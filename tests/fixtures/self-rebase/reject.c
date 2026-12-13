/* Negative controls for the original, single-slot guest rebase fixture only. */
#include "mp_cpu.h"
#include "mp_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CAP = 4 * 1024 * 1024, LIMIT = 128 };
typedef struct {
    mp_image *image;
    unsigned reads;
} control;

static int fetch(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    return mp_image_fetch(((control *)ctx)->image, addr, dst, n);
}

/* No stray pointer chase before rejecting a bad word. The non-mutated slot
 * may be followed only to the original marker, never to padding. */
static int read_word(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    control *c = ctx;
    if (c->reads == 0) {
        if (addr != c->image->const_addr || n != 8) return 0;
    } else if (c->reads != 1 || addr != c->image->data_addr || n != 4) return 0;
    ++c->reads;
    return mp_image_read(c->image, addr, dst, n);
}

static int rejected(mp_image *image, unsigned reads) {
    control c = {.image = image};
    mp_cpu cpu = {.pc = image->entry, .sp = UINT64_C(0x700002000)};
    for (unsigned i = 0; i < 30; ++i) cpu.x[i] = UINT64_MAX;
    /* No store callback: even one attempted STR would fault, not return 64. */
    const mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, LIMIT, fetch, read_word, NULL, &c);
    return stop == MP_CPU_EXIT && cpu.x[0] == 64 && cpu.sp == UINT64_C(0x700002000) &&
           c.reads == reads && cpu.pc >= image->text_addr &&
           cpu.pc - image->text_addr < image->text_size;
}

static int flip(mp_image *image, uint64_t addr, size_t n, unsigned reads) {
    uint8_t original[8], changed[8];
    if (!mp_image_read(image, addr, original, n)) return 0;
    for (size_t bit = 0; bit < n * 8; ++bit) {
        memcpy(changed, original, n);
        changed[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        if (!mp_image_write(image, addr, changed, n) || !rejected(image, reads)) {
            fprintf(stderr, "self-rebase: unexpected result for %zu-byte word bit %zu\n", n, bit);
            return 0;
        }
    }
    return mp_image_write(image, addr, original, n);
}

static int controls(const uint8_t *file, size_t n) {
    mp_image image = {0};
    const uint64_t slide = UINT64_C(0x312348000);
    if (!mp_image_open_bootstrap(&image, file, n, 0)) return 0;
    const int zero_rejected = rejected(&image, 0);
    mp_image_close(&image);
    if (!zero_rejected || !mp_image_open_bootstrap(&image, file, n, slide)) return 0;

    int ok = image.const_size == 8 && image.data_size == 8 &&
             flip(&image, image.const_addr, 8, 1) && flip(&image, image.data_addr, 4, 2);
    if (ok) {
        /* Restore and run the original once. Re-entry must fail on the slid
         * pointer itself, not because the harness has sealed __DATA_CONST. */
        mp_cpu cpu = {.pc = image.entry};
        uint8_t actual[8], expected[8];
        for (unsigned i = 0; i < 8; ++i) expected[i] = (uint8_t)(image.data_addr >> (8*i));
        ok = mp_cpu_run_mapped(&cpu, LIMIT, mp_image_fetch, mp_image_read, mp_image_write,
                               &image) == MP_CPU_EXIT && cpu.x[0] == 42 &&
             mp_image_read(&image, image.const_addr, actual, 8) &&
             !memcmp(actual, expected, 8) && !image.sealed && rejected(&image, 1);
    }
    mp_image_close(&image);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 1;
    uint8_t *file = malloc(CAP + 1u);
    const size_t n = file ? fread(file, 1, CAP + 1u, f) : 0;
    const int loaded = !ferror(f) && feof(f) && n && n <= CAP;
    fclose(f);
    const int ok = loaded && controls(file, n);
    free(file);
    if (!ok) {
        fputs("FAIL: self-rebase guest rejection controls\n", stderr);
        return 1;
    }
    puts("PASS: guest rejected zero slide, 64 slot and 32 marker mutations, and repeat rebase before a store");
    return 0;
}
