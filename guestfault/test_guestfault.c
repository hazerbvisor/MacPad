#include "mp_guestfault.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guestfault:%d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

static void first_wins(void) {
    mp_guestfault_t log;
    mp_guestfault_init(&log);
    const uint64_t base = UINT64_C(0x700001000);
    CHECK(mp_guestfault_record(&log, 8, base, 56, base + 36, MP_GUESTFAULT_SERVICE, 4, 7)
          == MP_GUESTFAULT_OK);
    CHECK(mp_guestfault_record(&log, 3, base, 44, base + 8, MP_GUESTFAULT_STOP, 0, 4)
          == MP_GUESTFAULT_OK);
    CHECK(mp_guestfault_record(&log, 8, base, 56, base + 40, MP_GUESTFAULT_STOP, 0, 3)
          == MP_GUESTFAULT_DUPLICATE);
    CHECK(log.count == 2 && log.entries[0].task == 8 && log.entries[1].task == 3);
    mp_guestfault_entry_t e;
    CHECK(mp_guestfault_get(&log, 8, &e) == MP_GUESTFAULT_OK);
    CHECK(e.task == 8 && e.pc_offset == 36 && e.kind == MP_GUESTFAULT_SERVICE &&
          e.operation == 4 && e.code == 7 && !e.reserved);
    CHECK(mp_guestfault_get(&log, 3, &e) == MP_GUESTFAULT_OK);
    CHECK(e.task == 3 && e.pc_offset == 8 && e.kind == MP_GUESTFAULT_STOP &&
          !e.operation && e.code == 4 && !e.reserved);
    uint8_t bytes[sizeof e];
    memcpy(bytes, &e, sizeof e);
    CHECK(mp_guestfault_get(&log, 2, &e) == MP_GUESTFAULT_NOT_FOUND);
    CHECK(mp_guestfault_get(&log, 0, &e) == MP_GUESTFAULT_INVALID);
    CHECK(mp_guestfault_get(&log, 8, NULL) == MP_GUESTFAULT_INVALID);
    CHECK(mp_guestfault_get(NULL, 8, &e) == MP_GUESTFAULT_INVALID);
    CHECK(!memcmp(bytes, &e, sizeof e));
    mp_guestfault_init(&log);
    CHECK(log.count == 0 && mp_guestfault_get(&log, 8, &e) == MP_GUESTFAULT_NOT_FOUND);
}

static void boundaries(void) {
    mp_guestfault_t log = {0};
    CHECK(mp_guestfault_record(&log, 1, UINT64_MAX, 1, UINT64_MAX, MP_GUESTFAULT_STOP, 0, 1)
          == MP_GUESTFAULT_OK);
    CHECK(mp_guestfault_record(&log, 2, 8, 8, 7, MP_GUESTFAULT_STOP, 0, 1) == MP_GUESTFAULT_OK);
    CHECK(mp_guestfault_record(&log, 3, 8, 8, 16, MP_GUESTFAULT_STOP, 0, 1) == MP_GUESTFAULT_OK);
    CHECK(mp_guestfault_record(&log, UINT32_MAX, 0, UINT32_MAX, UINT32_MAX - 1u,
                               MP_GUESTFAULT_SERVICE, 255, 255) == MP_GUESTFAULT_OK);
    CHECK(log.entries[0].pc_offset == 0 && log.entries[1].pc_offset == MP_GUESTFAULT_OUTSIDE &&
          log.entries[2].pc_offset == MP_GUESTFAULT_OUTSIDE &&
          log.entries[3].pc_offset == UINT32_MAX - 1u &&
          log.entries[3].operation == 255 && log.entries[3].code == 255);

    uint8_t bytes[sizeof log];
    memcpy(bytes, &log, sizeof log);
#define INVALID(id, base, size, kind, op, value) \
    CHECK(mp_guestfault_record(&log, id, base, size, 0, kind, op, value) == MP_GUESTFAULT_INVALID)
    INVALID(0, 0, 1, MP_GUESTFAULT_STOP, 0, 1);
    INVALID(4, 0, 0, MP_GUESTFAULT_STOP, 0, 1);
    INVALID(4, UINT64_MAX, 2, MP_GUESTFAULT_STOP, 0, 1);
    INVALID(4, 0, UINT64_C(1) << 32, MP_GUESTFAULT_STOP, 0, 1);
    INVALID(4, 0, 1, UINT64_MAX, 0, 1);
    INVALID(4, 0, 1, MP_GUESTFAULT_STOP, 1, 1);
    INVALID(4, 0, 1, MP_GUESTFAULT_SERVICE, 0, 1);
    INVALID(4, 0, 1, MP_GUESTFAULT_SERVICE, 256, 1);
    INVALID(4, 0, 1, MP_GUESTFAULT_SERVICE, 1, 0);
    INVALID(4, 0, 1, MP_GUESTFAULT_SERVICE, 1, UINT64_MAX);
#undef INVALID
    CHECK(!memcmp(bytes, &log, sizeof log));
}

static void capacity(void) {
    mp_guestfault_t log = {0};
    for (uint32_t id = 1; id <= MP_GUESTFAULT_CAPACITY; ++id)
        CHECK(mp_guestfault_record(&log, id, 0, 4, 0, MP_GUESTFAULT_STOP, 0, 3)
              == MP_GUESTFAULT_OK);
    uint8_t bytes[sizeof log];
    memcpy(bytes, &log, sizeof log);
    CHECK(mp_guestfault_record(&log, 1, 0, 4, 0, MP_GUESTFAULT_SERVICE, 1, 2)
          == MP_GUESTFAULT_DUPLICATE);
    CHECK(mp_guestfault_record(&log, UINT32_MAX, 0, 4, 0, MP_GUESTFAULT_SERVICE, 1, 2)
          == MP_GUESTFAULT_FULL);
    CHECK(!memcmp(bytes, &log, sizeof log));
}

int main(void) {
    first_wins();
    boundaries();
    capacity();
    puts("PASS: first guest failure per task, relative offsets, bounded reasons and full log");
    return 0;
}
