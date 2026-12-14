#include "mp_cachemeta.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

#define BASE UINT64_C(0x180000000)
enum { PAGE = 4096, M = 552, SUB = 640, UUID = 88 };

static void put(uint8_t *p, uint64_t x, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) p[i] = (uint8_t)(x >> (8 * i));
}

static void mapping(uint8_t *m, uint64_t addr, uint64_t off) {
    put(m, addr, 8);
    put(m + 8, PAGE, 8);
    put(m + 16, off, 8);
    put(m + 24, 1, 4);
    put(m + 28, 1, 4);
}

static void header(uint8_t *p, int child) {
    memcpy(p, "dyld_v1   arm64", 16);
    put(p + 16, M, 4);
    put(p + 20, child ? 2 : 1, 4);
    p[UUID] = child ? 2 : 1;
    p[UUID + 15] = 0x81;
    put(p + 104, 2, 8);
    put(p + 216, 1, 4);
    put(p + 224, BASE, 8);
    put(p + 232, 4 * PAGE, 8);
    put(p + 456, 1, 4);
    if (child) {
        mapping(p + M, BASE + 2 * PAGE, 0);
        mapping(p + M + 32, BASE + 3 * PAGE, PAGE);
    } else {
        mapping(p + M, BASE, 0);
        put(p + 392, SUB, 4);
        put(p + 396, 1, 4);
        p[SUB] = 2;
        p[SUB + 15] = 0x81;
        put(p + SUB + 16, 2 * PAGE, 8);
        memcpy(p + SUB + 24, ".01", 4);
    }
}

typedef struct {
    mp_cachemeta_file files[2];
    mp_cachemeta_target target;
} test_pair;

static void *reader(void *opaque) {
    const test_pair *pair = opaque;
    for (int i = 0; i < 256; ++i) {
        mp_cachemeta_report report;
        CHECK(mp_cachemeta_check(pair->files, 2, &pair->target, &report) == MP_CACHEMETA_OK);
        size_t index;
        uint64_t offset;
        CHECK(mp_cachemeta_locate(&report, BASE + 3 * PAGE + 4, 12, &index, &offset));
        CHECK(index == 1 && offset == PAGE + 4);
    }
    return NULL;
}

/* The last mapping of the second member is the only RX mapping. The
 * section is zero-filled inert test data, not a binary to execute. */
static void handoff_tests(void) {
    enum { SEG = 32, SEC = SEG + 72, ID = SEC + 80, IMAGE_ID = ID + 32,
           CODE = 256, META = 120, ENTRY = 128, LIMIT = 240, LAST = M + 32 };
    const uint64_t mh = BASE + 3 * PAGE, entry = mh + CODE + 4;
    uint8_t bytes[3 * PAGE + 1] = {0}, original[sizeof bytes];
    uint8_t *p = bytes + 1, *child = p + PAGE, *h = child + PAGE;
    header(p, 0);
    header(child, 1);
    mp_cachemeta_file files[] = {{p, PAGE}, {child, 2 * PAGE}};
    mp_cachemeta_target cache = {{1}, MP_CACHEMETA_ARM64, 2, 1};
    cache.uuid[15] = 0x81;
    mp_cachemeta_bootstrap boot = {{3}, BASE, 0};
    boot.image_uuid[15] = 0xcd;
    mp_cachemeta_handoff out;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_NO_DYLD);

    put(p + META, mh, 8);
    put(p + ENTRY, entry, 8);
    put(p + LIMIT, 2 * PAGE, 8);
    put(child + LAST + 24, 5, 4);
    put(child + LAST + 28, 5, 4);
    put(h, 0xfeedfacf, 4);
    put(h + 4, 0x0100000c, 4);
    put(h + 12, 7, 4);
    put(h + 16, 3, 4);
    put(h + 20, 208, 4);
    put(h + SEG, 0x19, 4);
    put(h + SEG + 4, 152, 4);
    memcpy(h + SEG + 8, "__TEXT", 6);
    put(h + SEG + 24, mh, 8);
    put(h + SEG + 32, PAGE, 8);
    put(h + SEG + 40, PAGE, 8);
    put(h + SEG + 48, PAGE, 8);
    put(h + SEG + 56, 5, 4);
    put(h + SEG + 60, 5, 4);
    put(h + SEG + 64, 1, 4);
    memcpy(h + SEC, "__text", 6);
    memcpy(h + SEC + 16, "__TEXT", 6);
    put(h + SEC + 32, mh + CODE, 8);
    put(h + SEC + 40, 8, 8);
    put(h + SEC + 48, PAGE + CODE, 4);
    put(h + SEC + 52, 2, 4);
    put(h + SEC + 64, 0x80000400, 4);
    put(h + ID, 15, 4);
    put(h + ID + 4, 32, 4);
    put(h + ID + 8, 12, 4);
    memcpy(h + ID + 12, "/usr/lib/dyld", 14);
    put(h + IMAGE_ID, 0x1b, 4);
    put(h + IMAGE_ID + 4, 24, 4);
    memcpy(h + IMAGE_ID + 8, boot.image_uuid, 16);
    memcpy(original, bytes, sizeof bytes);
    for (unsigned i = 0; i <= 2; ++i) {
        boot.slide = i * PAGE;
        CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_OK);
        CHECK(out.file_index == 1 && out.header_offset == PAGE && out.entry_offset == PAGE + CODE + 4);
        CHECK(out.header_va == mh + boot.slide && out.entry_va == entry + boot.slide);
        CHECK(out.text_va == mh + CODE + boot.slide && out.text_size == 8);
    }
    CHECK(!memcmp(bytes, original, sizeof bytes));
    /* A snapshot, not references into either member. */
    memset(bytes, 0, sizeof bytes);
    CHECK(out.entry_va == entry + 2 * PAGE && out.header_offset == PAGE);
    memcpy(bytes, original, sizeof bytes);
    boot.slide = 3 * PAGE;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_SLIDE);
    boot.slide = 1;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_SLIDE);
    boot.slide = PAGE;
    boot.region_base += PAGE;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_MAPPING);
    boot.region_base = BASE;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, NULL, &out) == MP_CACHEMETA_ARGUMENT);
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, NULL) == MP_CACHEMETA_ARGUMENT);
    CHECK(mp_cachemeta_check_dyld(files, 1, &cache, &boot, &out) == MP_CACHEMETA_SPLIT);

    const struct {
        uint8_t *p;
        unsigned width;
        uint64_t value;
        mp_cachemeta_status status;
    } bad[] = {
        {child + UUID, 1, 4, MP_CACHEMETA_UUID},
        {p + LIMIT, 8, UINT64_MAX, MP_CACHEMETA_SLIDE},
        {p + LIMIT, 8, PAGE + 1, MP_CACHEMETA_SLIDE},
        {p + META, 8, BASE + PAGE, MP_CACHEMETA_DYLD_IMAGE}, /* gap */
        {p + META, 8, mh + 8, MP_CACHEMETA_DYLD_IMAGE},
        {p + META, 8, 0, MP_CACHEMETA_DYLD_IMAGE},
        {p + ENTRY, 8, 0, MP_CACHEMETA_DYLD_ENTRY},
        {p + ENTRY, 8, entry + 1, MP_CACHEMETA_DYLD_ENTRY},
        {p + ENTRY, 8, entry + 4, MP_CACHEMETA_DYLD_ENTRY}, /* RX padding */
        {p + ENTRY, 8, BASE + 2 * PAGE, MP_CACHEMETA_DYLD_ENTRY},
        {p + ENTRY, 8, UINT64_MAX - 3, MP_CACHEMETA_DYLD_ENTRY},
        {p + ENTRY, 8, mh + ID, MP_CACHEMETA_DYLD_ENTRY},
        {child + LAST + 28, 4, 1, MP_CACHEMETA_DYLD_IMAGE}, /* max RX, initial R */
        {child + LAST + 8, 8, 239, MP_CACHEMETA_DYLD_IMAGE},
        {h, 4, 0, MP_CACHEMETA_DYLD_IMAGE},
        {h + 4, 4, 0x01000007, MP_CACHEMETA_CPU},
        {h + 8, 4, 0x80000002, MP_CACHEMETA_CPU},
        {h + 12, 4, 2, MP_CACHEMETA_DYLD_IMAGE},
        {h + 16, 4, UINT32_MAX, MP_CACHEMETA_DYLD_IMAGE},
        {h + 20, 4, 0, MP_CACHEMETA_DYLD_IMAGE},
        {h + ID + 4, 4, 0, MP_CACHEMETA_DYLD_IMAGE},
        {h + ID + 8, 4, 13, MP_CACHEMETA_DYLD_IMAGE},
        {h + ID + 25, 1, 9, MP_CACHEMETA_DYLD_IMAGE},
        {h + IMAGE_ID + 4, 4, UINT32_MAX, MP_CACHEMETA_DYLD_IMAGE},
        {h + IMAGE_ID + 23, 1, 1, MP_CACHEMETA_DYLD_UUID},
        {h + SEG + 24, 8, mh + 4, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEG + 40, 8, 0, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEG + 60, 4, 3, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEC + 32, 8, mh + 236, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEC + 40, 8, UINT64_MAX, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEC + 48, 4, CODE, MP_CACHEMETA_DYLD_IMAGE},
        {h + SEC + 64, 4, 0, MP_CACHEMETA_DYLD_IMAGE}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        put(bad[i].p, bad[i].value, bad[i].width);
        memset(&out, 0xa5, sizeof out);
        CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == bad[i].status);
        CHECK(!out.file_index && !out.header_offset && !out.entry_offset &&
              !out.header_va && !out.entry_va && !out.text_va && !out.text_size);
        memcpy(bytes, original, sizeof bytes);
    }
    /* The unslid set fits; adding the declared slide would wrap. */
    const uint64_t high = UINT64_MAX - 5 * PAGE + 1;
    put(p + 224, high, 8);
    put(child + 224, high, 8);
    put(p + M, high, 8);
    put(child + M, high + 2 * PAGE, 8);
    put(child + LAST, high + 3 * PAGE, 8);
    boot.region_base = high;
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_SLIDE);
    memcpy(bytes, original, sizeof bytes);
    boot.region_base = BASE;
    /* Metadata can describe arm64e, but the entry profile cannot. */
    cache.cpu = MP_CACHEMETA_ARM64E;
    memcpy(p, "dyld_v1  arm64e", 16);
    memcpy(child, "dyld_v1  arm64e", 16);
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_CPU);
    cache.cpu = MP_CACHEMETA_ARM64;
    memcpy(bytes, original, sizeof bytes);
    memcpy(boot.image_uuid, cache.uuid, 16);
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_DYLD_UUID);
    memset(boot.image_uuid, 0, 16);
    memset(h + IMAGE_ID + 8, 0, 16);
    CHECK(mp_cachemeta_check_dyld(files, 2, &cache, &boot, &out) == MP_CACHEMETA_DYLD_UUID);
    puts("cachemeta: synthetic in-cache dyld UUID, RX entry and slide provenance passed");
}

int main(void) {
    handoff_tests();
    /* Intentionally unaligned, self-authored metadata and zero padding only. */
    uint8_t bytes[3 * PAGE + 1] = {0};
    uint8_t *main_file = bytes + 1, *child = main_file + PAGE;
    header(main_file, 0);
    header(child, 1);
    test_pair pair = {{{main_file, PAGE}, {child, 2 * PAGE}},
                      {{1}, MP_CACHEMETA_ARM64, 2, 1}};
    pair.target.uuid[15] = 0x81;
    mp_cachemeta_report r;
    mp_cachemeta_target *target = &pair.target;
    mp_cachemeta_file *files = pair.files;
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_OK);
    CHECK(r.region_size == 4 * PAGE);
    CHECK(r.file_count == 2 && r.mapping_count == 3 && r.uuids[1][0] == 2);
    size_t index = 9;
    uint64_t offset = 99;
    CHECK(!mp_cachemeta_locate(&r, BASE, 0, &index, &offset));
    CHECK(!mp_cachemeta_locate(&r, BASE + PAGE, 1, &index, &offset));
    CHECK(!mp_cachemeta_locate(&r, BASE + 3 * PAGE - 1, 2, &index, &offset));
    CHECK(!mp_cachemeta_locate(&r, UINT64_MAX, 2, &index, &offset));
    CHECK(!mp_cachemeta_locate(&r, BASE, UINT64_MAX, &index, &offset));
    CHECK(index == 9 && offset == 99);
    CHECK(mp_cachemeta_locate(&r, BASE, PAGE, &index, &offset) && !index && !offset);
    CHECK(mp_cachemeta_locate(&r, BASE + 4 * PAGE - 1, 1, &index, &offset));
    CHECK(index == 1 && offset == 2 * PAGE - 1);

    pthread_t threads[2];
    uint8_t before[sizeof bytes];
    memcpy(before, bytes, sizeof bytes);
    for (unsigned i = 0; i < 2; ++i) CHECK(!pthread_create(&threads[i], NULL, reader, &pair));
    for (unsigned i = 0; i < 2; ++i) CHECK(!pthread_join(threads[i], NULL));
    CHECK(!memcmp(bytes, before, sizeof bytes));
    /* No borrowed UUID or mapping pointers survive validation. */
    child[UUID] = 5;
    put(child + M, 0, 8);
    CHECK(r.uuids[1][0] == 2 && mp_cachemeta_locate(&r, BASE + 2 * PAGE, 1, &index, &offset));
    CHECK(index == 1 && !offset);
    memcpy(bytes, before, sizeof bytes);

    CHECK(mp_cachemeta_check(files, 1, target, &r) == MP_CACHEMETA_SPLIT);
    CHECK(mp_cachemeta_check(files, MP_CACHEMETA_FILES + 1, target, &r) == MP_CACHEMETA_LIMIT);
    CHECK(mp_cachemeta_check(files, 2, NULL, &r) == MP_CACHEMETA_ARGUMENT);
    CHECK(mp_cachemeta_check(NULL, 2, target, &r) == MP_CACHEMETA_ARGUMENT);
    CHECK(mp_cachemeta_check(files, 2, target, NULL) == MP_CACHEMETA_ARGUMENT);
    target->cpu = MP_CACHEMETA_ARM64E;
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_CPU);
    memcpy(main_file, "dyld_v1  arm64e", 16);
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_CPU);
    memcpy(child, "dyld_v1  arm64e", 16);
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_OK);
    CHECK(r.region_size == 4 * PAGE);
    memcpy(bytes, before, sizeof bytes);
    target->cpu = MP_CACHEMETA_ARM64;
    target->uuid[15] ^= 1;
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_UUID);
    target->uuid[15] ^= 1;

    for (size_t i = 0; i < 2; ++i) {
        const size_t len = files[i].size;
        for (size_t n = 0; n < len; ++n) {
            files[i].size = n;
            CHECK(mp_cachemeta_check(files, 2, target, &r) != MP_CACHEMETA_OK);
            CHECK(!r.file_count && !r.mapping_count && !r.region_size);
        }
        files[i].size = MP_CACHEMETA_BYTES + 1;
        CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_LIMIT);
        files[i].size = len;
    }
    const struct {
        uint8_t *p;
        unsigned width;
        uint64_t value;
        mp_cachemeta_status status;
    } bad[] = {
        {main_file + 16, 4, 456, MP_CACHEMETA_HEADER},
        {main_file + 20, 4, UINT32_MAX, MP_CACHEMETA_LIMIT},
        {main_file + 312, 4, 800, MP_CACHEMETA_HEADER},
        {main_file + 232, 8, MP_CACHEMETA_REGION + 1, MP_CACHEMETA_LIMIT},
        {main_file + 224, 8, UINT64_MAX, MP_CACHEMETA_MAPPING},
        {main_file + 392, 4, M, MP_CACHEMETA_SPLIT},
        {main_file + 392, 4, UINT32_MAX - 7, MP_CACHEMETA_SPLIT},
        {main_file + 396, 4, UINT32_MAX, MP_CACHEMETA_LIMIT},
        {main_file + SUB + 15, 1, 0, MP_CACHEMETA_UUID},
        {main_file + SUB + 16, 8, UINT64_MAX, MP_CACHEMETA_SPLIT},
        {main_file + SUB + 16, 8, PAGE, MP_CACHEMETA_SPLIT},
        {child + 104, 8, 1, MP_CACHEMETA_FAMILY},
        {child + 456, 4, 0, MP_CACHEMETA_FAMILY},
        {child + 216, 4, 2, MP_CACHEMETA_FAMILY},
        {child + 220, 4, 512, MP_CACHEMETA_FAMILY},
        {child + 232, 8, 3 * PAGE, MP_CACHEMETA_SPLIT},
        {child + 396, 4, 1, MP_CACHEMETA_SPLIT},
        {child + UUID, 1, 3, MP_CACHEMETA_UUID},
        {child + M, 8, BASE + 128, MP_CACHEMETA_MAPPING},
        {child + M + 8, 8, UINT64_MAX, MP_CACHEMETA_MAPPING},
        {child + M + 24, 4, 7, MP_CACHEMETA_MAPPING},
        {child + M + 28, 4, 3, MP_CACHEMETA_MAPPING},
        {child + M + 32, 8, BASE + 2 * PAGE, MP_CACHEMETA_MAPPING},
        {child + M + 32, 8, UINT64_MAX, MP_CACHEMETA_MAPPING},
        {child + M + 48, 8, UINT64_MAX, MP_CACHEMETA_MAPPING}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        put(bad[i].p, bad[i].value, bad[i].width);
        CHECK(mp_cachemeta_check(files, 2, target, &r) == bad[i].status);
        CHECK(!r.file_count && !r.mapping_count && !r.uuids[0][0]);
        memcpy(bytes, before, sizeof bytes);
    }
    memset(main_file + SUB + 24, '.', 32);
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_SPLIT);
    memcpy(bytes, before, sizeof bytes);
    main_file[SUB] = child[UUID] = 1;
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_UUID);
    memset(main_file + SUB, 0, 16);
    memset(child + UUID, 0, 16);
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_UUID);
    put(main_file + 392, 0, 8);
    CHECK(mp_cachemeta_check(files, 1, target, &r) == MP_CACHEMETA_OK);
    CHECK(mp_cachemeta_check(files, 2, target, &r) == MP_CACHEMETA_SPLIT);
    puts("cachemeta: immutable metadata, split identities, limits and bounded lookup passed");
    return 0;
}
