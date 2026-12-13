#include "mp_surface.h"

#include "mp_surface_probe.h"
#include "../guestdata/mp_guestdata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "surface check failed at line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

#define DATA UINT64_C(0x100004000)
#define OK MP_SURFACE_OK

static int read_row(void *ctx, uint64_t address, uint8_t *out, size_t n) {
    return mp_guestdata_read(ctx, address, out, n) == MP_GUESTDATA_OK;
}

static const uint8_t pattern[16] = {
    255, 0, 0, 255,     0, 255, 0, 255,
    0, 0, 255, 255,     255, 255, 255, 255
};

static void check_probe(void) {
    uint8_t pixels[MP_SURFACE_PROBE_BYTES] = {15};
    CHECK(!mp_surface_probe_rgba(NULL, sizeof pixels));
    CHECK(!mp_surface_probe_rgba(pixels, sizeof pixels - 1));
    CHECK(!mp_surface_probe_rgba(pixels, SIZE_MAX));
    CHECK(pixels[0] == 15);
    for (size_t i = 0; i < 2; ++i) {
        memset(pixels, 0, sizeof pixels);
        CHECK(mp_surface_probe_rgba(pixels, sizeof pixels) == 1);
        CHECK(memcmp(pixels, pattern, sizeof pattern) == 0);
    }
}

static void seed_rows(mp_guestdata_t *memory) {
    mp_guestdata_init(memory);
    CHECK(mp_guestdata_add(memory, DATA, 8, MP_GUESTDATA_RW, pattern) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(memory, DATA + 16, 8, MP_GUESTDATA_RW, pattern + 8) == MP_GUESTDATA_OK);
}

static void check_pixels(void) {
    mp_guestdata_t memory;
    seed_rows(&memory);
    mp_surface *s = mp_surface_create(2, 2);
    CHECK(s && mp_surface_generation(s) == 1);
    mp_surface_frame frame = {0};
    CHECK(mp_surface_acquire(s, &frame) == MP_SURFACE_EMPTY);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, DATA, 16, read_row, &memory) == OK);
    CHECK(mp_surface_submit(s, 1, 2, MP_SURFACE_RGBA8, DATA, 8, read_row, &memory)
          == MP_SURFACE_UNMAPPED);
    mp_guestdata_init(&memory); /* Invalidate the source before acquiring. */
    CHECK(mp_surface_acquire(s, &frame) == OK);
    CHECK(frame.id == 1 && frame.generation == 1 && frame.width == 2 &&
          frame.height == 2 && frame.bytes_per_row == 8);
    CHECK(memcmp(frame.pixels, pattern, sizeof pattern) == 0);
    CHECK(mp_surface_destroy(s) == MP_SURFACE_BUSY);
    seed_rows(&memory);
    CHECK(mp_surface_submit(s, 1, 2, MP_SURFACE_RGBA8, DATA, 16, read_row, &memory) == OK);
    CHECK(mp_surface_resize(s, 0, 1) == MP_SURFACE_INVALID);
    CHECK(mp_surface_resize(s, 1, 1) == OK);
    CHECK(mp_surface_generation(s) == 2);
    mp_surface_frame next = {0};
    CHECK(mp_surface_acquire(s, &next) == MP_SURFACE_EMPTY); /* Pending #2 was discarded. */
    CHECK(mp_surface_submit(s, 1, 3, MP_SURFACE_RGBA8, DATA, 16, read_row, &memory)
          == MP_SURFACE_STALE);
    CHECK(mp_surface_submit(s, 2, 1, MP_SURFACE_RGBA8, DATA + 16, 4, read_row, &memory) == OK);
    CHECK(mp_surface_acquire(s, &next) == OK && next.width == 1 && next.height == 1);
    CHECK(next.generation == 2 && next.id == 1 && next.bytes_per_row == 4);
    CHECK(memcmp(next.pixels, pattern + 8, 4) == 0);
    CHECK(mp_surface_release(s, 2, 1) == OK);
    CHECK(mp_surface_release(s, 2, 1) == MP_SURFACE_STALE);
    CHECK(memcmp(frame.pixels, pattern, sizeof pattern) == 0); /* Old frame still held. */
    CHECK(mp_surface_release(s, 1, 1) == OK);
    CHECK(mp_surface_destroy(s) == OK);
}

static int fill(void *ctx, uint64_t address, uint8_t *out, size_t n) {
    (void)ctx;
    memset(out, (uint8_t)address, n);
    return 1;
}

static void check_queue(void) {
    mp_surface *s = mp_surface_create(1, 1);
    CHECK(s);
    for (uint64_t i = 1; i <= 3; ++i)
        CHECK(mp_surface_submit(s, 1, i, MP_SURFACE_RGBA8, i, 4, fill, NULL) == OK);
    CHECK(mp_surface_submit(s, 1, 4, MP_SURFACE_RGBA8, 4, 4, fill, NULL) == MP_SURFACE_BUSY);
    mp_surface_frame frames[3];
    for (size_t i = 0; i < 3; ++i) {
        if (i) CHECK(mp_surface_submit(s, 1, i + 3, MP_SURFACE_RGBA8, i + 3, 4, fill, NULL) == OK);
        CHECK(mp_surface_acquire(s, &frames[i]) == OK && frames[i].id == i + 3);
        mp_surface_frame empty;
        CHECK(mp_surface_acquire(s, &empty) == MP_SURFACE_EMPTY);
    }
    CHECK(mp_surface_submit(s, 1, 6, MP_SURFACE_RGBA8, 6, 4, fill, NULL) == MP_SURFACE_BUSY);
    CHECK(mp_surface_release(s, 1, 4) == OK);
    CHECK(mp_surface_submit(s, 1, 6, MP_SURFACE_RGBA8, 6, 4, fill, NULL) == OK);
    CHECK(mp_surface_release(s, 1, 4) == MP_SURFACE_STALE);
    CHECK(mp_surface_submit(s, 1, 6, MP_SURFACE_RGBA8, 6, 4, fill, NULL) == MP_SURFACE_STALE);
    CHECK(mp_surface_submit(s, 1, 2, MP_SURFACE_RGBA8, 6, 4, fill, NULL) == MP_SURFACE_STALE);
    CHECK(frames[0].pixels[0] == 3 && frames[2].pixels[0] == 5);
    CHECK(mp_surface_resize(s, 32, 32) == OK);
    CHECK(mp_surface_submit(s, 2, 1, MP_SURFACE_RGBA8, 0, 128, fill, NULL) == OK);
    CHECK(mp_surface_release(s, 1, 3) == OK);
    CHECK(mp_surface_submit(s, 2, 2, MP_SURFACE_RGBA8, 1, 128, fill, NULL) == OK);
    CHECK(mp_surface_release(s, 1, 5) == OK);
    CHECK(mp_surface_acquire(s, &frames[0]) == OK);
    CHECK(frames[0].bytes_per_row == 128 && frames[0].pixels[4095] == 129);
    CHECK(mp_surface_release(s, 2, 2) == OK && mp_surface_destroy(s) == OK);
}

static int reenter(void *ctx, uint64_t address, uint8_t *out, size_t n) {
    mp_surface_frame frame;
    CHECK(mp_surface_resize(ctx, 1, 1) == MP_SURFACE_BUSY);
    CHECK(mp_surface_destroy(ctx) == MP_SURFACE_BUSY);
    CHECK(mp_surface_acquire(ctx, &frame) == MP_SURFACE_BUSY);
    CHECK(mp_surface_release(ctx, 1, 1) == MP_SURFACE_BUSY);
    CHECK(mp_surface_submit(ctx, 1, 1, MP_SURFACE_RGBA8, address, n, fill, NULL) == MP_SURFACE_BUSY);
    memset(out, 0xab, n);
    return -1; /* Not an exact success. */
}

static void check_bounds(void) {
    CHECK(!mp_surface_create(0, 2) && !mp_surface_create(2, SIZE_MAX));
    CHECK(!mp_surface_create(SIZE_MAX, 1) && !mp_surface_create(4096, 4096));
    mp_surface *s = mp_surface_create(1, 2);
    CHECK(s);
    CHECK(mp_surface_submit(s, 1, 1, 999, 0, 4, fill, NULL) == MP_SURFACE_INVALID);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, 0, 3, fill, NULL) == MP_SURFACE_INVALID);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, 0, SIZE_MAX, fill, NULL)
          == MP_SURFACE_INVALID);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, UINT64_MAX - 6, 4, fill, NULL)
          == MP_SURFACE_INVALID);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, 0, 4, reenter, s) == MP_SURFACE_UNMAPPED);
    mp_surface_frame frame;
    CHECK(mp_surface_acquire(s, &frame) == MP_SURFACE_EMPTY);
    CHECK(mp_surface_submit(s, 1, 1, MP_SURFACE_RGBA8, UINT64_MAX - 7, 4, fill, NULL) == OK);
    CHECK(mp_surface_acquire(s, &frame) == OK);
    CHECK(frame.pixels[0] == 248 && frame.pixels[7] == 252);
    CHECK(mp_surface_release(s, 1, 1) == OK && mp_surface_destroy(s) == OK);
}

int main(void) {
    check_probe();
    check_pixels();
    check_queue();
    check_bounds();
    puts("surfaces: interpreted RGBA pattern, padded rows, resize, delayed releases and limits passed");
    return 0;
}
