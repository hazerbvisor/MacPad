#include "mp_chain_inventory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "inventory line %d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

enum { TEXT = 0x400, CONST = 0x4000, DATA = 0x8000, LINK = 0xc000, SIZE = LINK + 112 };
#define NEXT(x) ((uint64_t)(x) << 51)
#define VM UINT64_C(0x100000000)
#define SLIDE UINT64_C(0x160000000)

static void put(uint8_t *at, uint64_t n, unsigned width) {
    for (unsigned i = 0; i < width; ++i) at[i] = (uint8_t)(n >> (i * 8));
}

/* Construct just the fields consumed from the mapper plus file-backed slot
 * and metadata bytes. No live segment pointers, no machine instructions. */
static mp_image sample(uint8_t *f, uint32_t format) {
    memset(f, 0, SIZE);
    const uint64_t base = VM + SLIDE;
    const uint64_t preferred = format == 2 ? VM : 0;
    mp_image im = {
        .bootstrap = 1, .filetype = MP_IMAGE_DYLINKER, .file = f, .size = SIZE,
        .base = base, .slide = SLIDE, .segment_count = 4,
        .segments = {
            {.vmaddr = base, .vmsize = CONST, .filesize = CONST},
            {.vmaddr = base + CONST, .vmsize = 16384, .fileoff = CONST, .filesize = 16384},
            {.vmaddr = base + DATA, .vmsize = 16384, .fileoff = DATA, .filesize = 16384},
            {.vmaddr = base + LINK, .vmsize = 4096, .fileoff = LINK, .filesize = 112}
        },
        .text_addr = base + TEXT, .text_size = 16,
        .const_addr = base + CONST, .const_size = 12288,
        .data_addr = base + DATA, .data_size = 96, .chained = {LINK, 112}
    };
    uint8_t *h = f + LINK;
    put(h + 4, 32, 4);
    put(h + 8, 112, 4);
    put(h + 12, 112, 4);
    put(h + 20, 1, 4);
    put(h + 32, 4, 4);
    put(h + 40, 24, 4);
    put(h + 44, 56, 4);
    put(h + 56, 32, 4);
    put(h + 60, 4096, 2);
    put(h + 62, format, 2);
    put(h + 64, CONST, 8);
    put(h + 76, 3, 2);
    put(h + 78, 8, 2);
    put(h + 80, 0xffff, 2);
    put(h + 82, 4088, 2);
    put(h + 88, 24, 4);
    put(h + 92, 4096, 2);
    put(h + 94, format, 2);
    put(h + 96, DATA, 8);
    put(h + 108, 1, 2);
    put(h + 110, 16, 2);
    put(f + CONST + 8, NEXT(4) | (preferred + DATA), 8);
    put(f + CONST + 24, preferred + TEXT, 8);
    put(f + CONST + 12280, preferred + DATA + 4, 8);
    put(f + DATA + 16, preferred + CONST + 8, 8);
    return im;
}

static void reject(const mp_image *im) {
    mp_chain_inventory out;
    memset(&out, 0x7f, sizeof out);
    CHECK(!mp_chain_inventory_read(im, &out));
    CHECK(!out.count && !out.page_size && !out.pointer_format);
    for (size_t i = 0; i < MP_CHAIN_SLOTS; ++i)
        CHECK(!out.slots[i].slot_offset && !out.slots[i].target_offset);
}

static void verify(uint8_t *f, uint32_t format) {
    mp_image im = sample(f, format);
    uint8_t original[SIZE];
    memcpy(original, f, SIZE);
    mp_chain_inventory out;
    CHECK(mp_chain_inventory_read(&im, &out));
    CHECK(out.count == 4 && out.page_size == 4096 && out.pointer_format == format);
    const mp_chain_slot expected[] = {
        {CONST + 8, DATA}, {CONST + 24, TEXT}, {CONST + 12280, DATA + 4}, {DATA + 16, CONST + 8}
    };
    for (size_t i = 0; i < out.count; ++i)
        CHECK(out.slots[i].slot_offset == expected[i].slot_offset &&
              out.slots[i].target_offset == expected[i].target_offset);
    CHECK(!memcmp(original, f, SIZE));
    CHECK(!mp_chain_inventory_read(&im, NULL));
    for (size_t n = 0; n < SIZE; ++n) {
        im.size = n;
        reject(&im);
    }
    im.size = SIZE;
    for (uint32_t n = 0; n < 112; ++n) {
        im.chained.size = n;
        reject(&im);
    }
    im.chained.size = 112;
    /* Force late errors after a successful first segment. No partial output. */
    const struct { size_t at; uint64_t value; unsigned width; } bad[] = {
        {0, 1, 4}, {4, 28, 4}, {8, 111, 4}, {12, 113, 4}, {16, 1, 4}, {20, 2, 4},
        {24, 1, 4}, {28, 1, 4}, {32, 5, 4}, {36, 24, 4}, {40, 0, 4}, {44, 24, 4},
        {48, 56, 4}, {52, 1, 4}, {56, 24, 4}, {60, 8192, 2}, {62, 1, 2},
        {64, UINT64_MAX, 8}, {72, 32, 4}, {76, 0, 2}, {76, 65535, 2}, {76, 5, 2},
        {78, 4, 2}, {78, 0x8001, 2}, {82, 0xffff, 2}, {82, 4092, 2}, {85, 1, 1},
        {88, 32, 4}, {92, 16384, 2}, {94, format == 2 ? 6u : 2u, 2}, {96, CONST, 8},
        {108, 0, 2}, {110, 96, 2}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        put(f + LINK + bad[i].at, bad[i].value, bad[i].width);
        reject(&im);
        CHECK(!memcmp(f, original, LINK));
        memcpy(f + LINK, original + LINK, 112);
    }
    const uint64_t t = (format == 2 ? VM : 0) + DATA;
    const uint64_t words[] = {
        0, t | (UINT64_C(1) << 63), t | (UINT64_C(1) << 36), t | (UINT64_C(1) << 50),
        t | NEXT(1), t | NEXT(4095), t + 1, t + 96, t - DATA + TEXT - 4, t - DATA + LINK
    };
    for (size_t i = 0; i < sizeof words / sizeof *words; ++i) {
        put(f + DATA + 16, words[i], 8);
        reject(&im);
    }
    im = sample(f, format);
    put(f + CONST + 12280, t | NEXT(2), 8);
    reject(&im); /* Next would cross the page boundary. */
    im = sample(f, format);
    im.segments[2].fileoff = UINT64_MAX;
    reject(&im);
    im = sample(f, format);
    im.segments[2].filesize = 23;
    reject(&im);
    im = sample(f, format);
    im.chained.offset = UINT32_MAX;
    reject(&im);
    im = sample(f, format);
    im.bootstrap = 0;
    reject(&im);
}

static void capacity(uint8_t *f) {
    mp_image im = sample(f, 6);
    /* 126 from the first page + two later records. */
    for (size_t i = 0; i < MP_CHAIN_SLOTS - 2; ++i)
        put(f + CONST + 8 + i*8, DATA | (i == MP_CHAIN_SLOTS - 3 ? 0 : NEXT(2)), 8);
    mp_chain_inventory out;
    CHECK(mp_chain_inventory_read(&im, &out) && out.count == MP_CHAIN_SLOTS);
    put(f + DATA + 16, NEXT(2) | TEXT, 8);
    put(f + DATA + 24, TEXT, 8);
    reject(&im);
}

/* Optional integration with the original LLD fixture. Never fetch or run. */
static void linked(const char *path) {
    const size_t limit = 4 * 1024 * 1024;
    uint8_t *f = malloc(limit + 1);
    FILE *fd = fopen(path, "rb");
    CHECK(fd && f);
    size_t n = fread(f, 1, limit + 1, fd);
    CHECK(n && n <= limit && feof(fd) && !ferror(fd) && !fclose(fd));
    for (unsigned i = 1; i <= 2; ++i) {
        mp_image im;
        mp_chain_inventory out;
        CHECK(mp_image_open_bootstrap(&im, f, n, SLIDE * i));
        CHECK(mp_chain_inventory_read(&im, &out) && out.count == 1);
        CHECK(out.pointer_format == 2);
        CHECK(out.slots[0].slot_offset == im.const_addr - im.base);
        CHECK(out.slots[0].target_offset == im.data_addr - im.base);
        uint8_t bytes[8] = {0};
        CHECK(mp_image_write(&im, im.const_addr, bytes, 8));
        mp_image_seal(&im);
        CHECK(mp_chain_inventory_read(&im, &out) && out.count == 1);
        CHECK(out.slots[0].target_offset == im.data_addr - im.base);
        CHECK(mp_image_read(&im, im.const_addr, bytes, 8));
        for (size_t j = 0; j < sizeof bytes; ++j) CHECK(!bytes[j]);
        mp_image_close(&im);
        reject(&im);
    }
    free(f);
    puts("inventory: linked bootstrap slot confirmed from immutable file at two slides");
}

int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 2);
    uint8_t raw[SIZE + 1];
    reject(NULL);
    verify(raw + 1, 2);
    verify(raw + 1, 6);
    capacity(raw + 1);
    puts("inventory: two segments, sparse pages, raw and relative targets, malformed spans and cap passed");
    if (argc == 2) linked(argv[1]);
    return 0;
}
