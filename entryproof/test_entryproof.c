#include "mp_entryproof.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); \
} } while (0)

enum { PAGE = 4096, ENTRY = 0x410 };
#define SLIDE UINT64_C(0x200000000)
#define SP UINT64_C(0x700001008)

/* Original sparse test vector, not a Mach-O. Digest of the full array,
 * precomputed for this test. Never install this issuer in the app. */
static const uint8_t vector[4 * PAGE] = {[ENTRY] = 0xe0, 3, 0, 0x91};
static const uint8_t digest[32] = {
    0x9b,0x76,0x7b,0x77,0xfd,0xbc,0xb7,0x64,0x61,0x84,0x2e,0x22,0x78,0x62,0xc3,0x8b,
    0xc0,0xfd,0x89,0x66,0x44,0xd4,0x45,0xd7,0x06,0x99,0xe5,0x80,0x13,0x7a,0x7e,0x22
};

typedef struct {
    unsigned calls;
    int answer;
    uint32_t replacement; /* Deliberately misbehaving test issuer. */
} test_source;

static int issue(void *opaque, const mp_bootplan_pin *pin, const mp_bootplan_image *im,
                 uint64_t offset, uint8_t bytes[4]) {
    test_source *s = opaque;
    ++s->calls;
    if (offset != ENTRY || pin->file_size != sizeof vector || pin->uuid[0] != 1 ||
        pin->cache_uuid[0] != 2 || memcmp(im->sha256, digest, sizeof digest))
        return 0;
    memcpy(bytes, vector + offset, 4);
    if (s->replacement)
        for (unsigned i = 0; i < 4; ++i) bytes[i] = (uint8_t)(s->replacement >> (8 * i));
    return s->answer;
}

int main(void) {
    mp_bootplan_pin pin = {
        .uuid = {1}, .cache_uuid = {2}, .file_size = sizeof vector,
        .max_slide = SLIDE, .cache_start = 0x180000000ULL,
        .cache_size = PAGE, .page_size = PAGE
    };
    mp_bootplan_image im = {
        .uuid = {1}, .file_size = sizeof vector, .cputype = 0x0100000c,
        .filetype = 7, .header_flags = 5, .platform = 1, .header_size = 768,
        .text_addr = 1024, .text_offset = 1024, .text_size = 256, .entry = ENTRY,
        .fixups_offset = 3 * PAGE, .fixups_size = 32, .count = 4,
        .segments = {
            {MP_BOOTPLAN_TEXT, 5, 5, 0, 0, PAGE, 0, PAGE},
            {MP_BOOTPLAN_DATA, 3, 3, 0x10, PAGE, PAGE, PAGE, PAGE},
            {MP_BOOTPLAN_DATA, 3, 3, 0, 2 * PAGE, PAGE, 2 * PAGE, PAGE},
            {MP_BOOTPLAN_LINKEDIT, 1, 1, 0, 3 * PAGE, PAGE, 3 * PAGE, PAGE}
        }
    };
    memcpy(pin.sha256, digest, sizeof digest);
    memcpy(im.sha256, digest, sizeof digest);
    test_source source = {.answer = 1};
    mp_entryproof_result report;
#define RUN(delta, stack, callback) \
    mp_entryproof_check(&pin, &im, delta, stack, callback, &source, &report)
#define BLOCK(expr, why, reads) do { \
    source.calls = 0; report = (mp_entryproof_result){99, 99}; \
    CHECK((expr) == MP_ENTRYPROOF_ ## why); \
    CHECK(!report.entry_offset && !report.next_offset && source.calls == (reads)); \
} while (0)
    BLOCK(RUN(SLIDE, SP, NULL), DENIED, 0);
    BLOCK(RUN(0, SP, issue), DENIED, 0);
    BLOCK(RUN(SLIDE, 0, issue), DENIED, 0);
    BLOCK(RUN(SLIDE, SP + 1, issue), DENIED, 0);
    BLOCK(RUN(SLIDE - 1, SP, issue), PLAN, 0);
    CHECK(mp_entryproof_check(&pin, &im, SLIDE, SP, issue, &source, NULL) ==
          MP_ENTRYPROOF_DENIED && !source.calls);
    pin.sha256[31] ^= 1;
    BLOCK(RUN(SLIDE, SP, issue), PLAN, 0);
    im.sha256[31] ^= 1; /* Pin copied from untrusted input still fails the issuer. */
    BLOCK(RUN(SLIDE, SP, issue), DENIED, 1);
    pin.sha256[31] ^= 1;
    im.sha256[31] ^= 1;
    im.cpusubtype = UINT32_C(0x80000002);
    BLOCK(RUN(SLIDE, SP, issue), PLAN, 0);
    im.cpusubtype = 0;
    im.header_flags = 0x85;
    BLOCK(RUN(SLIDE, SP, issue), PLAN, 0);
    im.header_flags = 5;
    im.segments[2].flags = 4;
    BLOCK(RUN(SLIDE, SP, issue), PLAN, 0);
    im.segments[2].flags = 0;
    im.entry = im.text_addr + im.text_size;
    BLOCK(RUN(SLIDE, SP, issue), PLAN, 0);
    im.entry = ENTRY + 4;
    BLOCK(RUN(SLIDE, SP, issue), DENIED, 1);
    im.entry = ENTRY;
    source.answer = -1;
    BLOCK(RUN(SLIDE, SP, issue), DENIED, 1);
    source.answer = 0;
    BLOCK(RUN(SLIDE, SP, issue), DENIED, 1);
    source.answer = 1;

    /* NOP, PACIASP, PACIBSP, BTI C, SVC, RET, MOV W0,WSP, MOV X1,SP. */
    const uint32_t unexpected[] = {0xd503201f, 0xd503233f, 0xd503237f, 0xd503245f,
                                   0xd4001001, 0xd65f03c0, 0x110003e0, 0x910003e1};
    for (size_t i = 0; i < sizeof unexpected / sizeof *unexpected; ++i) {
        source.replacement = unexpected[i];
        BLOCK(RUN(SLIDE, SP, issue), WORD, 1);
    }
    for (unsigned bit = 0; bit < 32; ++bit) {
        source.replacement = UINT32_C(0x910003e0) ^ (UINT32_C(1) << bit);
        BLOCK(RUN(SLIDE, SP, issue), WORD, 1);
    }
    source = (test_source){.answer = 1};
    CHECK(RUN(SLIDE, SP, issue) == MP_ENTRYPROOF_RETIRED && source.calls == 1);
    CHECK(report.entry_offset == ENTRY && report.next_offset == ENTRY + 4);
    CHECK(RUN(PAGE, SP - 8, issue) == MP_ENTRYPROOF_RETIRED && source.calls == 2);
    CHECK(report.entry_offset == ENTRY && report.next_offset == ENTRY + 4);
    puts("entryproof: original SP handoff retired once; identity and opcode gates passed");
    return 0;
}
