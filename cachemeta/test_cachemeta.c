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

int main(void) {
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
            CHECK(!r.file_count && !r.mapping_count);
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
