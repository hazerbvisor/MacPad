#include "mp_guestcall.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guestcall:%d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

enum { PATH = 0x1000, DST = 0x2000, CODE = 0x3000, TASK = 7, OTHER = 8 };
static const uint8_t blob[] = {0, 7, 0xff, 42};
static const mp_guestfs_file_t files[] = {
    {TASK, "/cfg", blob, sizeof blob}, {OTHER, "/cfg", "other", 5},
    {TASK, "/empty", NULL, 0}
};

typedef struct {
    mp_guestfs_t fs;
    mp_guestdata_t mem;
    uint64_t x[31];
} fixture;

static void setup(fixture *t) {
    memset(t, 0, sizeof *t);
    CHECK(mp_guestfs_init(&t->fs, files, sizeof files / sizeof *files) == MP_GUESTFS_OK);
    mp_guestdata_init(&t->mem);
    CHECK(mp_guestdata_add(&t->mem, PATH, 11, MP_GUESTDATA_RO, "/cfg\0/empty") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&t->mem, DST, 8, MP_GUESTDATA_RW, "........") == MP_GUESTDATA_OK);
    /* Adjacent RW regions are still distinct. */
    CHECK(mp_guestdata_add(&t->mem, DST + 8, 8, MP_GUESTDATA_RW, "........") == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&t->mem, CODE, 8, MP_GUESTDATA_RX, NULL) == MP_GUESTDATA_OK);
    for (size_t i = 4; i < 31; ++i) t->x[i] = 1000u + i;
}

/* A successful lookup followed by a failed copy must not consume a live ID.
 * Snapshot bytes rather than comparing the padding of separate structs. */
static void reject(fixture *t, uint32_t owner, uint64_t op, mp_guestcall_status_t error,
                   uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    uint8_t before[sizeof *t];
    t->x[0] = a; t->x[1] = b; t->x[2] = c; t->x[3] = d;
    memcpy(before, t, sizeof *t);
    CHECK(mp_guestcall_dispatch(&t->fs, &t->mem, owner, op, t->x) == error);
    CHECK(!memcmp(before, t, sizeof *t));
}

static void config(void) {
    fixture t;
    setup(&t);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_TOO_SMALL, PATH, 4, DST, 3);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_EMPTY, PATH + 5, 6, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_LIMIT, PATH, 4, DST, UINT64_MAX);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_INVALID, PATH, 5, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_SOURCE, PATH + 8, 4, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_NOT_FOUND, PATH, 3, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_DESTINATION, PATH, 4, DST + 1, 8);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_DESTINATION, PATH, 4, PATH, 4);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_DESTINATION, PATH, 4, CODE, 4);
    reject(&t, TASK, MP_GUESTCALL_CONFIG, MP_GUESTCALL_DESTINATION, PATH, 4, UINT64_MAX, 4);
    reject(&t, 0, MP_GUESTCALL_CONFIG, MP_GUESTCALL_INVALID, PATH, 4, DST, 8);
    reject(&t, TASK, UINT64_C(0x100000003), MP_GUESTCALL_INVALID, PATH, 4, DST, 8);

    /* An overlapping output is safe: the path has already been copied. */
    CHECK(mp_guestdata_write(&t.mem, DST, "/cfg", 4) == MP_GUESTDATA_OK);
    t.x[0] = DST; t.x[1] = 4; t.x[2] = DST; t.x[3] = 8;
    uint8_t fs_before[sizeof t.fs], out[8];
    memcpy(fs_before, &t.fs, sizeof t.fs);
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_CONFIG, t.x) == MP_GUESTCALL_OK);
    CHECK(t.x[0] == 4 && t.x[1] == 4 && t.x[2] == DST && t.x[3] == 8);
    CHECK(!memcmp(fs_before, &t.fs, sizeof t.fs));
    CHECK(mp_guestdata_read(&t.mem, DST, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(!memcmp(out, blob, sizeof blob) && !memcmp(out + 4, "....", 4));
    for (size_t i = 4; i < 31; ++i) CHECK(t.x[i] == 1000u + i);
}

static void handles(void) {
    fixture t;
    setup(&t);
    reject(&t, TASK, MP_GUESTCALL_OPEN, MP_GUESTCALL_LIMIT, PATH, UINT64_MAX, 0, 0);
    reject(&t, TASK, MP_GUESTCALL_OPEN, MP_GUESTCALL_INVALID, PATH, 0, 0, 0);
    reject(&t, TASK, MP_GUESTCALL_OPEN, MP_GUESTCALL_SOURCE, UINT64_MAX, 4, 0, 0);
    t.x[0] = PATH; t.x[1] = 4;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_OPEN, t.x) == MP_GUESTCALL_OK);
    const uint64_t h = t.x[0];
    CHECK(h && h <= UINT32_MAX && t.x[1] == sizeof blob);
    reject(&t, OTHER, MP_GUESTCALL_PREAD, MP_GUESTCALL_BAD_HANDLE, h, 0, DST, 8);
    reject(&t, OTHER, MP_GUESTCALL_CLOSE, MP_GUESTCALL_BAD_HANDLE, h, 0, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CLOSE, MP_GUESTCALL_BAD_HANDLE, h | (UINT64_C(1) << 32), 0, 0, 0);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_RANGE, h, UINT64_MAX, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_LIMIT, h, 0, DST, UINT64_MAX);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_DESTINATION, h, 3, DST + 7, 2);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_DESTINATION, h, 4, CODE, 8);
    t.x[0] = h; t.x[1] = sizeof blob; t.x[2] = DST; t.x[3] = 8;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_PREAD, t.x) == MP_GUESTCALL_OK);
    CHECK(!t.x[0]); /* exact EOF */
    t.x[0] = h; t.x[1] = 2;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_PREAD, t.x) == MP_GUESTCALL_OK);
    CHECK(t.x[0] == 2 && t.x[1] == 2 && t.x[2] == DST && t.x[3] == 8);
    uint8_t out[8];
    CHECK(mp_guestdata_read(&t.mem, DST, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(!memcmp(out, blob + 2, 2) && !memcmp(out + 2, "......", 6));
    t.x[0] = h; t.x[2] = UINT64_MAX; t.x[3] = 0;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_PREAD, t.x) == MP_GUESTCALL_OK);
    CHECK(!t.x[0]);
    t.x[0] = h;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_CLOSE, t.x) == MP_GUESTCALL_OK);
    CHECK(!t.x[0]);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_BAD_HANDLE, h, 0, DST, 8);
    reject(&t, TASK, MP_GUESTCALL_CLOSE, MP_GUESTCALL_BAD_HANDLE, h, 0, 0, 0);
    CHECK(mp_guestfs_task_exit(&t.fs, TASK) == MP_GUESTFS_OK);
    reject(&t, TASK, MP_GUESTCALL_OPEN, MP_GUESTCALL_NOT_FOUND, PATH, 4, 0, 0);
}

static void maximum_span(void) {
    fixture t;
    setup(&t);
    static const uint8_t bytes[MP_GUESTFS_MAX_READ] = {0xa5, [MP_GUESTFS_MAX_READ - 1] = 0x5a};
    const mp_guestfs_file_t f = {TASK, "/cfg", bytes, sizeof bytes};
    CHECK(mp_guestfs_init(&t.fs, &f, 1) == MP_GUESTFS_OK);
    t.x[0] = PATH; t.x[1] = 4;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_OPEN, t.x) == MP_GUESTCALL_OK);
    const uint64_t h = t.x[0], base = UINT64_MAX - (sizeof bytes - 1);
    mp_guestdata_init(&t.mem);
    CHECK(mp_guestdata_add(&t.mem, base, sizeof bytes, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_LIMIT, h, 0, base, sizeof bytes + 1);
    reject(&t, TASK, MP_GUESTCALL_PREAD, MP_GUESTCALL_DESTINATION, h, 0, base + 1, sizeof bytes);
    t.x[0] = h; t.x[1] = 0; t.x[2] = base; t.x[3] = sizeof bytes;
    CHECK(mp_guestcall_dispatch(&t.fs, &t.mem, TASK, MP_GUESTCALL_PREAD, t.x) == MP_GUESTCALL_OK);
    uint8_t out[sizeof bytes];
    CHECK(t.x[0] == sizeof bytes);
    CHECK(mp_guestdata_read(&t.mem, base, out, sizeof out) == MP_GUESTDATA_OK);
    CHECK(!memcmp(out, bytes, sizeof bytes));
}

int main(void) {
    config();
    handles();
    maximum_span();
    puts("PASS: fixture file calls validate guest spans, ownership and atomic publication");
    return 0;
}
