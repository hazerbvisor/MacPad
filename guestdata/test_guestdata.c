#include "mp_guestdata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(1); \
    } \
} while (0)

static void isolation(void) {
    mp_guestdata_t a, b;
    mp_guestdata_init(&a);
    mp_guestdata_init(&b);
    char seed[] = "ping";
    char out[4];
    CHECK(mp_guestdata_add(&a, 100, 4, MP_GUESTDATA_RW, seed) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&b, 100, 4, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    seed[0] = 'X';
    CHECK(mp_guestdata_read(&a, 100, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "ping", sizeof out) == 0);
    CHECK(mp_guestdata_read(&b, 100, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "\0\0\0\0", sizeof out) == 0);
    CHECK(mp_guestdata_write(&b, 100, "pong", 4) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_read(&a, 100, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "ping", sizeof out) == 0);
    mp_guestdata_init(&a);
    CHECK(mp_guestdata_read(&a, 100, out, sizeof out) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&b, 100, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "pong", sizeof out) == 0);
}

static void guards(void) {
    mp_guestdata_t d;
    mp_guestdata_init(&d);
    CHECK(mp_guestdata_add(&d, 8, 4, MP_GUESTDATA_RO, "seed") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 4, 4, MP_GUESTDATA_RW, "abcd") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 0, 4, MP_GUESTDATA_RW, "wxyz") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 1, 2, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OVERLAP);
    CHECK(mp_guestdata_add(&d, 4, 4, MP_GUESTDATA_RO, NULL) == MP_GUESTDATA_OVERLAP);
    CHECK(mp_guestdata_add(&d, 7, 10, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OVERLAP);
    CHECK(mp_guestdata_add(&d, 20, 2, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 19, 2, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OVERLAP);

    char out[8];
    memset(out, '?', sizeof out);
    CHECK(mp_guestdata_read(&d, 3, out, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&d, 7, out, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&d, 12, out, 1) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&d, 1, out, SIZE_MAX) == MP_GUESTDATA_RANGE);
    CHECK(memcmp(out, "????????", 8) == 0);
    CHECK(mp_guestdata_write(&d, 8, "mind", 4) == MP_GUESTDATA_READ_ONLY);
    CHECK(mp_guestdata_write(&d, 3, "!!", 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_write(&d, 7, "!!", 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_write(&d, 4, "!", SIZE_MAX) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&d, 0, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "wxyz", 4) == 0);
    CHECK(mp_guestdata_read(&d, 4, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "abcd", 4) == 0);
    CHECK(mp_guestdata_read(&d, 8, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "seed", 4) == 0);
    CHECK(mp_guestdata_write(&d, 7, "!", 1) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_read(&d, 4, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "abc!", 4) == 0);
}

static void fetch_permissions(void) {
    mp_guestdata_t d;
    char out[4];
    mp_guestdata_init(&d);
    CHECK(mp_guestdata_add(&d, 0, 4, MP_GUESTDATA_RW, "data") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 4, 4, MP_GUESTDATA_RX, "code") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 8, 4, MP_GUESTDATA_RX, "next") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 12, 4, MP_GUESTDATA_RO, "text") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, UINT64_MAX - 3, 4, MP_GUESTDATA_RX, "last") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_fetch(&d, 4, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "code", sizeof out) == 0);
    CHECK(mp_guestdata_write(&d, 4, "oops", 4) == MP_GUESTDATA_READ_ONLY);
    CHECK(mp_guestdata_read(&d, 4, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "code", sizeof out) == 0);
    CHECK(mp_guestdata_fetch(&d, UINT64_MAX - 3, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "last", sizeof out) == 0);
    CHECK(mp_guestdata_fetch(&d, UINT64_MAX, out, 1) == MP_GUESTDATA_OK);
    CHECK(out[0] == 't');

    memset(out, '?', sizeof out);
    CHECK(mp_guestdata_fetch(NULL, 4, out, 4) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_fetch(&d, 4, NULL, 4) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_fetch(&d, 4, out, 0) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_fetch(&d, 0, out, 4) == MP_GUESTDATA_NOT_EXECUTABLE);
    CHECK(mp_guestdata_fetch(&d, 12, out, 4) == MP_GUESTDATA_NOT_EXECUTABLE);
    CHECK(mp_guestdata_fetch(&d, 3, out, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_fetch(&d, 6, out, 4) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_fetch(&d, 10, out, 4) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_fetch(&d, 16, out, 1) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_fetch(&d, 4, out, SIZE_MAX) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_fetch(&d, UINT64_MAX, out, 2) == MP_GUESTDATA_RANGE);
    CHECK(memcmp(out, "????", sizeof out) == 0);

    CHECK(mp_guestdata_check_write(NULL, 0, 1) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_check_write(&d, 0, 0) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_check_write(&d, 0, 4) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_check_write(&d, 3, 1) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_check_write(&d, 3, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_check_write(&d, 4, 4) == MP_GUESTDATA_READ_ONLY);
    CHECK(mp_guestdata_check_write(&d, 12, 4) == MP_GUESTDATA_READ_ONLY);
    CHECK(mp_guestdata_check_write(&d, 16, 4) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_check_write(&d, 0, SIZE_MAX) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_check_write(&d, UINT64_MAX, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_write(&d, 3, "!!", 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_read(&d, 0, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "data", sizeof out) == 0);
    CHECK(mp_guestdata_fetch(&d, 4, out, 4) == MP_GUESTDATA_OK);
    CHECK(memcmp(out, "code", sizeof out) == 0);
}

static void limits(void) {
    mp_guestdata_t d;
    uint8_t byte = 3;
    mp_guestdata_init(&d);
    CHECK(mp_guestdata_add(&d, 0, 0, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_add(&d, 0, 1, (mp_guestdata_mode_t)7, NULL) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_read(NULL, 0, &byte, 1) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_read(&d, 0, NULL, 1) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_write(&d, 0, &byte, 0) == MP_GUESTDATA_INVALID);
    CHECK(mp_guestdata_add(&d, UINT64_MAX, 2, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_add(&d, UINT64_MAX - 1, 2, MP_GUESTDATA_RW, "ab") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_read(&d, UINT64_MAX, &byte, 1) == MP_GUESTDATA_OK && byte == 'b');
    CHECK(mp_guestdata_read(&d, UINT64_MAX, &byte, 2) == MP_GUESTDATA_RANGE);
    CHECK(mp_guestdata_write(&d, UINT64_MAX, "X", 1) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_read(&d, UINT64_MAX, &byte, 1) == MP_GUESTDATA_OK && byte == 'X');
    CHECK(mp_guestdata_add(&d, 0, MP_GUESTDATA_CAPACITY, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_FULL);
    CHECK(mp_guestdata_add(&d, 0, MP_GUESTDATA_CAPACITY - 2, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 5000, 1, MP_GUESTDATA_RO, NULL) == MP_GUESTDATA_FULL);
    mp_guestdata_init(&d);
    for (size_t i = 0; i < MP_GUESTDATA_REGIONS; ++i)
        CHECK(mp_guestdata_add(&d, i, 1, MP_GUESTDATA_RO, NULL) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&d, 900, 1, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_FULL);
}

int main(void) {
    isolation();
    guards();
    fetch_permissions();
    limits();
    puts("guestdata: isolated buffers, read/write/fetch permissions, atomic boundaries and limits passed");
    return 0;
}
