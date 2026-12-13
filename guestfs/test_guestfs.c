#include "mp_guestfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guestfs:%d: %s\n", __LINE__, #test); exit(1); \
} } while (0)
#define OK(call) CHECK((call) == MP_GUESTFS_OK)

static const uint8_t data[] = {0xff, 0, 7, 0xe0, 42};
static const mp_guestfs_file_t fixtures[] = {
    {1, "/config", data, sizeof data},
    {2, "/config", "second", 6},
    {1, "/empty", NULL, 0},
    {1, "/lib/probe-v1.0_2.dylib", data, 2}
};

static void names(void) {
    mp_guestfs_t fs;
    OK(mp_guestfs_init(&fs, NULL, 0));
    uint32_t h = 99;
    size_t n = 98;
    CHECK(mp_guestfs_open(&fs, 1, "/config", 7, &h, &n) == MP_GUESTFS_NOT_FOUND);
    const char *bad[] = {
        "", "/", "config", "/config/", "//config", "/a//b", "/.", "/..",
        "/a/../b", "/./b", "/a/.", "/a/..", "/a\\b", "/%2e", "/a b", "/\xff"
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        mp_guestfs_file_t malformed = {1, bad[i], NULL, 0};
        CHECK(mp_guestfs_init(&fs, &malformed, 1) == MP_GUESTFS_INVALID);
        CHECK(mp_guestfs_open(&fs, 1, bad[i], strlen(bad[i]), &h, &n) == MP_GUESTFS_INVALID);
    }
    CHECK(mp_guestfs_open(&fs, 1, "/config\0x", 9, &h, &n) == MP_GUESTFS_INVALID);
    CHECK(mp_guestfs_open(&fs, 1, "/config", 8, &h, &n) == MP_GUESTFS_INVALID);
    CHECK(mp_guestfs_open(&fs, 1, "/x", SIZE_MAX, &h, &n) == MP_GUESTFS_INVALID);
    CHECK(mp_guestfs_open(&fs, 1, NULL, 2, &h, &n) == MP_GUESTFS_INVALID);
    CHECK(h == 99 && n == 98);

    char max[MP_GUESTFS_MAX_PATH + 2];
    memset(max, 'a', sizeof max);
    max[0] = '/';
    max[sizeof max - 1] = 0;
    mp_guestfs_file_t file = {1, max, NULL, 0};
    CHECK(mp_guestfs_init(&fs, &file, 1) == MP_GUESTFS_INVALID);
    max[MP_GUESTFS_MAX_PATH] = 0;
    OK(mp_guestfs_init(&fs, &file, 1));
    OK(mp_guestfs_open(&fs, 1, max, MP_GUESTFS_MAX_PATH, &h, &n));
    CHECK(n == 0);
}

static void isolation(void) {
    mp_guestfs_t fs;
    OK(mp_guestfs_init(&fs, fixtures, sizeof fixtures / sizeof *fixtures));
    const char key[7] = {'/', 'c', 'o', 'n', 'f', 'i', 'g'};
    uint32_t h1, h2, h3;
    size_t n;
    OK(mp_guestfs_open(&fs, 1, key, sizeof key, &h1, &n));
    CHECK(n == sizeof data);
    OK(mp_guestfs_open(&fs, 2, key, sizeof key, &h2, &n));
    CHECK(n == 6 && h1 != h2);
    CHECK(mp_guestfs_open(&fs, 3, key, sizeof key, &h3, &n) == MP_GUESTFS_NOT_FOUND);
    CHECK(mp_guestfs_open(&fs, 1, "/Config", 7, &h3, &n) == MP_GUESTFS_NOT_FOUND);
    CHECK(mp_guestfs_open(&fs, 0, key, sizeof key, &h3, &n) == MP_GUESTFS_INVALID);

    /* A failed initialization may not invalidate the live namespace. */
    mp_guestfs_file_t bad[] = {fixtures[0], fixtures[0]};
    CHECK(mp_guestfs_init(&fs, bad, 2) == MP_GUESTFS_INVALID);
    CHECK(mp_guestfs_init(&fs, bad, MP_GUESTFS_MAX_FILES + 1) == MP_GUESTFS_LIMIT);
    bad[0].length = SIZE_MAX;
    CHECK(mp_guestfs_init(&fs, bad, 1) == MP_GUESTFS_LIMIT);
    bad[0] = (mp_guestfs_file_t){1, "/a", NULL, 1};
    CHECK(mp_guestfs_init(&fs, bad, 1) == MP_GUESTFS_INVALID);
    bad[0] = (mp_guestfs_file_t){0, "/a", NULL, 0};
    CHECK(mp_guestfs_init(&fs, bad, 1) == MP_GUESTFS_INVALID);

    uint8_t out[8] = {0};
    const uint8_t unchanged[8] = {0};
    n = 123;
    CHECK(mp_guestfs_pread(&fs, 2, h1, 0, out, 1, &n) == MP_GUESTFS_BAD_HANDLE);
    CHECK(mp_guestfs_close(&fs, 2, h1) == MP_GUESTFS_BAD_HANDLE);
    CHECK(mp_guestfs_pread(&fs, 1, h1, UINT64_MAX, out, 1, &n) == MP_GUESTFS_RANGE);
    CHECK(mp_guestfs_pread(&fs, 1, h1, 6, out, 1, &n) == MP_GUESTFS_RANGE);
    CHECK(mp_guestfs_pread(&fs, 1, h1, 0, out, SIZE_MAX, &n) == MP_GUESTFS_LIMIT);
    CHECK(mp_guestfs_pread(&fs, 1, h1, 0, NULL, 1, &n) == MP_GUESTFS_INVALID);
    CHECK(mp_guestfs_pread(&fs, 1, h1, 0, out, 1, NULL) == MP_GUESTFS_INVALID);
    CHECK(n == 123 && !memcmp(out, unchanged, sizeof out));

    OK(mp_guestfs_pread(&fs, 1, h1, sizeof data, out, sizeof out, &n));
    CHECK(!n && !memcmp(out, unchanged, sizeof out));
    OK(mp_guestfs_pread(&fs, 1, h1, 0, NULL, 0, &n));
    CHECK(!n);
    OK(mp_guestfs_pread(&fs, 1, h1, 3, out, sizeof out, &n));
    CHECK(n == 2 && !memcmp(out, data + 3, 2) && out[2] == 0);
    OK(mp_guestfs_pread(&fs, 1, h1, 0, out, 3, &n));
    CHECK(n == 3 && !memcmp(out, data, 3) && out[3] == 0);
    OK(mp_guestfs_close(&fs, 1, h1));
    OK(mp_guestfs_open(&fs, 1, "/empty", 6, &h3, &n));
    CHECK(h3 != h1 && !n);
    CHECK(mp_guestfs_close(&fs, 1, h1) == MP_GUESTFS_BAD_HANDLE);
    CHECK(mp_guestfs_pread(&fs, 1, h1, 0, out, 3, &n) == MP_GUESTFS_BAD_HANDLE);
    OK(mp_guestfs_pread(&fs, 1, h3, 0, out, sizeof out, &n));
    CHECK(!n && !memcmp(out, data, 3));
    OK(mp_guestfs_task_exit(&fs, 1));
    CHECK(mp_guestfs_close(&fs, 1, h3) == MP_GUESTFS_BAD_HANDLE);
    CHECK(mp_guestfs_open(&fs, 1, key, sizeof key, &h3, &n) == MP_GUESTFS_NOT_FOUND);
    OK(mp_guestfs_pread(&fs, 2, h2, 0, out, sizeof out, &n));
    CHECK(n == 6 && !memcmp(out, "second", 6));
    OK(mp_guestfs_close(&fs, 2, h2));
}

static void limits(void) {
    mp_guestfs_t fs;
    static uint8_t bytes[MP_GUESTFS_MAX_READ + 1];
    bytes[MP_GUESTFS_MAX_READ - 1] = 17;
    bytes[MP_GUESTFS_MAX_READ] = 33;
    const mp_guestfs_file_t f = {1, "/blob", bytes, sizeof bytes};
    OK(mp_guestfs_init(&fs, &f, 1));
    uint32_t handles[MP_GUESTFS_MAX_HANDLES];
    size_t n;
    for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
        OK(mp_guestfs_open(&fs, 1, "/blob", 5, &handles[i], &n));
    uint32_t h = 0;
    CHECK(mp_guestfs_open(&fs, 1, "/blob", 5, &h, &n) == MP_GUESTFS_FULL);
    CHECK(!h && n == sizeof bytes);
    uint8_t out[MP_GUESTFS_MAX_READ];
    OK(mp_guestfs_pread(&fs, 1, handles[0], 0, out, sizeof out, &n));
    CHECK(n == sizeof out && out[n - 1] == 17);
    OK(mp_guestfs_pread(&fs, 1, handles[0], n, out, sizeof out, &n));
    CHECK(n == 1 && out[0] == 33);
    OK(mp_guestfs_close(&fs, 1, handles[0]));
    fs.last_id = UINT32_MAX - 1; /* Force the final legal ID in this test. */
    OK(mp_guestfs_open(&fs, 1, "/blob", 5, &h, &n));
    CHECK(h == UINT32_MAX);
    OK(mp_guestfs_close(&fs, 1, h));
    CHECK(mp_guestfs_open(&fs, 1, "/blob", 5, &h, &n) == MP_GUESTFS_LIMIT);
    CHECK(h == UINT32_MAX);
}

int main(void) {
    names();
    isolation();
    limits();
    puts("PASS: read-only fixture names, owner isolation, atomic reads, EOF and stale handles");
    return 0;
}
