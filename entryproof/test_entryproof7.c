#include "mp_entryproof7.h"
#include "../startup/mp_startup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "original7.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); \
} } while (0)
#define CACHE UINT64_C(0x180000000)
#define APP UINT64_C(0x100000000)
#define STACK UINT64_C(0x700000000)

typedef struct {
    const uint8_t *reference;
    const uint8_t *evidence;
    size_t length;
    int grant;
    unsigned calls;
} owner;

/* Test-only. Compare full originals, including non-ARM bytes and wrapper
 * padding. The test can also explicitly nominate a negative vector to
 * exercise the structural and opcode gates independently of identity. */
static int check_original(void *context, const uint8_t *bytes, size_t length,
                          const mp_entryproof7_pin *pin, const mp_entryproof7_layout *layout) {
    owner *src = context;
    const uint8_t uuid[16] = {[15] = 4}, cache[16] = {[15] = 1};
    ++src->calls;
    if (length != src->length || memcmp(bytes, src->reference, length) ||
        memcmp(pin->evidence_sha256, src->evidence, 32) || memcmp(pin->uuid, uuid, 16) ||
        memcmp(pin->cache_uuid, cache, 16) || layout->cache_start != CACHE ||
        layout->cache_size != 16 * PAGE) return 0;
    return src->grant;
}

static unsigned refused, passed;
static mp_entryproof_status run(const uint8_t *bytes, size_t length, const mp_entryproof7_pin *pin,
                                const mp_entryproof7_layout *layout, owner *src) {
    mp_entryproof_result result = {17, 18};
    if (src) src->calls = 0;
    const mp_entryproof_status status = mp_entryproof7_check(bytes, length, pin, layout,
        src ? check_original : NULL, src, &result);
    if (status == MP_ENTRYPROOF_RETIRED) {
        CHECK(result.entry_offset == ENTRY && result.next_offset == ENTRY + 4);
        CHECK(src && src->calls == 1);
        ++passed;
    } else {
        CHECK(!result.entry_offset && !result.next_offset && (!src || src->calls <= 1));
        ++refused;
    }
    return status;
}

static void exercise(int fat) {
    const size_t n = fat ? sizeof original : THIN, off = fat ? OFFSET : 0;
    owner src = {fat ? original : original + OFFSET, fat ? fat_pin : thin_pin, n, 1, 0};
    uint8_t *candidate = malloc(n), *variant = malloc(n);
    CHECK(candidate && variant);
    /* Only captured immutable snapshots reach the gate, never files or
     * reinterpretations of the auxiliary profiler's JSON. */
    CHECK((fat ? sizeof fat_data : sizeof thin_data) == n);
    memcpy(candidate, fat ? fat_data : thin_data, n);
    mp_entryproof7_pin pin = fat ? fat_identity : thin_identity;
    const uint64_t *cache = fat ? fat_cache : thin_cache;
    const mp_entryproof7_pin saved = pin;
    uint8_t stack[PAGE];
    const char *argv[] = {"probe", NULL};
    const char *apple[] = {"executable_path=probe", NULL};
    mp_startup_t frame;
    CHECK(mp_startup_build(stack, sizeof stack, STACK, APP, argv, NULL, apple, &frame));
    const mp_entryproof7_layout good = {PAGE, APP, 2 * PAGE, cache[0], cache[1],
                                       STACK, sizeof stack, frame.sp};
    mp_entryproof7_layout l = good;
#define RUN() run(candidate, n, &pin, &l, &src)
    CHECK(RUN() == MP_ENTRYPROOF_RETIRED);
    l.slide = UINT64_C(0x440008000);
    CHECK(RUN() == MP_ENTRYPROOF_RETIRED);
    l.slide = CACHE - THIN; /* half-open reservations can touch */
    CHECK(RUN() == MP_ENTRYPROOF_RETIRED);
    l.slide = (UINT64_C(1) << 48) - THIN;
    CHECK(RUN() == MP_ENTRYPROOF_RETIRED);
    l = good;
    CHECK(run(NULL, n, &pin, &l, &src) == MP_ENTRYPROOF_DENIED && !src.calls);
    CHECK(run(candidate, n, NULL, &l, &src) == MP_ENTRYPROOF_DENIED && !src.calls);
    CHECK(run(candidate, n, &pin, NULL, &src) == MP_ENTRYPROOF_DENIED && !src.calls);
    CHECK(run(candidate, n, &pin, &l, NULL) == MP_ENTRYPROOF_DENIED);
    CHECK(run(candidate, n - 1, &pin, &l, &src) == MP_ENTRYPROOF_DENIED && !src.calls);
    CHECK(mp_entryproof7_check(candidate, n, &pin, &l, check_original, &src, NULL) ==
          MP_ENTRYPROOF_DENIED && !src.calls);
    src.grant = -1;
    CHECK(RUN() == MP_ENTRYPROOF_DENIED && src.calls == 1);
    src.grant = 0;
    CHECK(RUN() == MP_ENTRYPROOF_DENIED && src.calls == 1);
    src.grant = 1;

#define DENY(change) do { change; CHECK(RUN() == MP_ENTRYPROOF_DENIED); pin = saved; l = good; } while (0)
    DENY(pin.file_size = UINT64_MAX);
    DENY(pin.slice_size = UINT64_MAX);
    DENY(pin.slice_offset = UINT64_MAX - PAGE + 1);
    DENY(pin.entry_offset = UINT64_MAX - 3);
    DENY(pin.entry_offset = THIN);
    DENY(pin.entry_offset++);
    DENY(memset(pin.uuid, 0, 16));
    DENY(memset(pin.cache_uuid, 0, 16));
    DENY(memcpy(pin.cache_uuid, pin.uuid, 16));
    DENY(memset(pin.evidence_sha256, 0, 32));
    DENY(pin.uuid[5] ^= 1);
    DENY(pin.cache_uuid[7] ^= 1);
    DENY(l.cache_size -= PAGE);
    DENY(l.cache_start += PAGE);
    for (unsigned i = 0; i < 256; ++i) {
        DENY(pin.evidence_sha256[i / 8] ^= (uint8_t)(1u << (i % 8)));
    }
    candidate[n - 1] ^= 1; /* trailing bytes outside the slice for FAT */
    CHECK(RUN() == MP_ENTRYPROOF_DENIED);
    candidate[n - 1] ^= 1;
    if (fat) {
        candidate[ENTRY] ^= 1; /* non-ARM slice */
        CHECK(RUN() == MP_ENTRYPROOF_DENIED);
        candidate[ENTRY] ^= 1;
    }

#define BAD_PLAN(change) do { change; CHECK(RUN() == MP_ENTRYPROOF_PLAN); pin = saved; l = good; } while (0)
    BAD_PLAN(pin.entry_offset -= 4);
    BAD_PLAN(pin.slice_size -= 4);
    if (fat) BAD_PLAN(pin.slice_offset -= PAGE);
    BAD_PLAN(l.slide = 0);
    BAD_PLAN(l.slide += 4096);
    BAD_PLAN(l.slide = UINT64_MAX - PAGE + 1);
    BAD_PLAN(l.slide = (UINT64_C(1) << 48) - THIN + PAGE);
    BAD_PLAN(l.slide = CACHE - THIN + PAGE);
    BAD_PLAN(l.slide = CACHE + l.cache_size - PAGE);
    BAD_PLAN(l.slide = APP);
    BAD_PLAN(l.slide = STACK);
    BAD_PLAN(l.app_start = CACHE + PAGE);
    BAD_PLAN(l.app_start = STACK);
    BAD_PLAN(l.app_size = UINT64_MAX - PAGE + 1);
    BAD_PLAN(l.app_start = 0);
    BAD_PLAN(l.stack_size = 0);
    BAD_PLAN(l.stack_size = 5 * PAGE);
    BAD_PLAN(l.stack_start = CACHE + PAGE; l.sp = l.stack_start + 512);
    BAD_PLAN(l.sp = STACK + MP_STARTUP_HEADROOM - 8);
    BAD_PLAN(l.sp = STACK + PAGE - 48);
    BAD_PLAN(l.sp += 4);

    /* First demand denial by the independent reference. Then isolate the
     * structural check using the same deliberately malformed original in
     * a separate buffer as the reference. No system files are accepted. */
#define REJECT_AT(pos, bits, why) do { \
    const size_t at_ = (pos); \
    CHECK(at_ < n); \
    candidate[at_] ^= (uint8_t)(bits); \
    CHECK(RUN() == MP_ENTRYPROOF_DENIED); \
    memcpy(variant, src.reference, n); \
    variant[at_] ^= (uint8_t)(bits); \
    owner broken_issuer = {variant, src.evidence, n, 1, 0}; \
    CHECK(run(candidate, n, &pin, &l, &broken_issuer) == MP_ENTRYPROOF_ ## why); \
    candidate[at_] ^= (uint8_t)(bits); \
} while (0)
    if (fat) {
        REJECT_AT(32, 0x80, PLAN); /* FAT subtype capability mismatch */
        REJECT_AT(7, 1, PLAN);     /* Undeclared trailer as third record */
    }
    const size_t bad_meta[] = {
        8, 11, 12, 24, 28, 32 + 56, 32 + 60, /* CPU, role, header, RX */
        104 + 48, 104 + 64 + 3, 184 + 16, 184 + 32, 184 + 48,
        184 + 56, 184 + 60, 184 + 64, 264 + 64, /* non-code section */
        504 + 68, 1672 + 68, 1672 + 72 + 16, /* CONST, TPRO */
        1992, 2144 + 8, 2216 + 272, /* command, UUID, thread PC */
        8 * PAGE + 16, 8 * PAGE + 64 + 6, 8 * PAGE + 64 + 22 /* chains */
    };
    for (size_t i = 0; i < sizeof bad_meta / sizeof *bad_meta; ++i) {
        REJECT_AT(off + bad_meta[i], 1, PLAN);
    }
    REJECT_AT(off + 184 + 52, 32, PLAN); /* invalid alignment exponent */
    for (size_t page = 2; page <= 6; ++page) {
        size_t first = (page == 2 || page == 6) ? 16 : 0;
        REJECT_AT(off + page * PAGE + first + 7, 0x40, PLAN); /* bind */
    }
    for (unsigned i = 0; i < 32; ++i) {
        REJECT_AT(off + ENTRY + i / 8, 1u << (i % 8), WORD);
    }
    CHECK(!memcmp(candidate, src.reference, n));
    free(variant);
    free(candidate);
}

int main(void) {
    exercise(0);
    exercise(1);
    printf("entryproof7: %u original thin/FAT one-word checks, %u refusals\n", passed, refused);
    return 0;
}
