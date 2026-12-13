#include "mp_bootplan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #e); exit(1); \
} } while (0)
#define BASE UINT64_C(0x100000000)
#define SLIDE UINT64_C(0x200000000)
#define START (BASE + SLIDE)

/* All facts are invented independently of any Apple build. UUIDs and
 * digests here are distinct opaque test labels, not attestations. */
static mp_bootplan_pin expected(uint32_t page) {
    return (mp_bootplan_pin){
        .uuid = {1}, .sha256 = {2}, .cache_uuid = {3}, .file_size = 4 * page,
        .preferred_base = BASE, .max_slide = SLIDE, .cache_start = 0x180000000ULL,
        .cache_size = 0x10000000, .page_size = page
    };
}

static mp_bootplan_image source(uint32_t page) {
    return (mp_bootplan_image){
        .uuid = {1}, .sha256 = {2}, .cputype = 0x0100000c, .cpusubtype = 0,
        .platform = 1, .filetype = 7, .header_flags = 1, .file_size = 4 * page,
        .header_size = 864, .entry = BASE + 1024, .text_addr = BASE + 1024,
        .text_offset = 1024, .text_size = 256,
        .fixups_offset = 3 * page + 32, .fixups_size = 128,
        .count = 4,
        .segments = {
            {MP_BOOTPLAN_TEXT, 5, 5, 0, BASE, page, 0, page},
            {MP_BOOTPLAN_DATA, 3, 3, 0x10, BASE + page, page, 2 * page, page},
            {MP_BOOTPLAN_DATA, 3, 3, 0, BASE + 2 * page, page, page, 24},
            {MP_BOOTPLAN_LINKEDIT, 1, 1, 0, BASE + 3 * page, page, 3 * page, page}
        }
    };
}

static void exercise(uint32_t page) {
    mp_bootplan_image im = source(page);
    mp_bootplan_pin pin = expected(page);
    mp_bootplan plan;
    const uint64_t ro = START + page, rw = START + 2 * page;
    CHECK(mp_bootplan_check(&pin, &im, SLIDE, &plan) == MP_BOOTPLAN_OK);
    CHECK(plan.entry == START + 1024 && plan.text_addr == START + 1024);
    CHECK(plan.fixups_addr == START + 3 * page + 32 && plan.fixups_size == 128);
    CHECK(im.entry == BASE + 1024 && im.segments[1].vmaddr == BASE + page);
    im.segments[1].flags = 0;
    pin.uuid[0] = 9;
    CHECK(plan.uuid[0] == 1 && plan.sha256[0] == 2);
    CHECK(mp_bootplan_can_fetch(&plan, plan.entry));
    CHECK(mp_bootplan_can_fetch(&plan, plan.entry + 252));
    CHECK(!mp_bootplan_can_fetch(&plan, plan.entry + 1));
    CHECK(!mp_bootplan_can_fetch(&plan, plan.entry + 256));
    CHECK(!mp_bootplan_can_fetch(&plan, START));
    CHECK(!mp_bootplan_can_fetch(&plan, ro));
    CHECK(!mp_bootplan_can_fetch(&plan, rw));
    CHECK(!mp_bootplan_can_fetch(&plan, plan.fixups_addr));
    CHECK(!mp_bootplan_can_store(&plan, plan.entry, 4));
    CHECK(!mp_bootplan_can_store(&plan, plan.fixups_addr, 4));
    CHECK(!mp_bootplan_can_store(&plan, ro, 0));
    CHECK(!mp_bootplan_can_store(&plan, rw - 4, 8)); /* Adjacent RW ranges. */
    CHECK(!mp_bootplan_can_store(&plan, rw, UINT64_MAX));
    CHECK(mp_bootplan_can_store(&plan, ro, page));
    CHECK(mp_bootplan_can_store(&plan, rw, page));
    uint64_t off = 0;
    CHECK(mp_bootplan_slot(&plan, ro + 8, &off) && off == 2 * page + 8);
    CHECK(mp_bootplan_slot(&plan, rw + 16, &off) && off == page + 16);
    CHECK(!mp_bootplan_slot(&plan, rw + 24, &off)); /* RW BSS, no file. */
    CHECK(!mp_bootplan_slot(&plan, rw + 1, &off));
    CHECK(!mp_bootplan_slot(&plan, ro, NULL));
    CHECK(!mp_bootplan_slot(&plan, plan.entry, &off));
    CHECK(!mp_bootplan_slot(&plan, UINT64_MAX, &off) && off == page + 16);
    CHECK(!mp_bootplan_lock(&plan, rw, page));
    CHECK(!mp_bootplan_lock(&plan, ro, page - 1));
    CHECK(!mp_bootplan_lock(&plan, ro, 2 * page));
    CHECK(!mp_bootplan_lock(&plan, ro + 8, page));
    CHECK(mp_bootplan_can_store(&plan, ro, 8));
    CHECK(mp_bootplan_lock(&plan, ro, page));
    CHECK(mp_bootplan_lock(&plan, ro, page));
    CHECK(plan.segments[1].maxprot == 1 && plan.segments[1].initprot == 1);
    CHECK(!mp_bootplan_can_store(&plan, ro, 8));
    CHECK(!mp_bootplan_slot(&plan, ro, &off));
    CHECK(mp_bootplan_can_store(&plan, rw, page));
    CHECK(mp_bootplan_can_fetch(&plan, plan.entry));
}

static void multiple_ranges(void) {
    mp_bootplan_image im = source(4096);
    mp_bootplan_pin pin = expected(4096);
    mp_bootplan plan;
    im.count = 6;
    im.file_size = pin.file_size = 5 * 4096;
    im.segments[5] = im.segments[3];
    im.segments[5].vmaddr += 3 * 4096;
    im.segments[4] = (mp_bootplan_segment){MP_BOOTPLAN_DATA, 3, 3, 0,
                                           BASE + 5 * 4096, 4096, 0, 0};
    im.segments[3] = (mp_bootplan_segment){MP_BOOTPLAN_DATA, 3, 3, 0x10,
                                           BASE + 4 * 4096, 4096, 4 * 4096, 4096};
    CHECK(mp_bootplan_check(&pin, &im, 0, &plan) == MP_BOOTPLAN_OK);
    CHECK(mp_bootplan_lock(&plan, BASE + 4096, 4096));
    CHECK(!mp_bootplan_can_store(&plan, BASE + 3 * 4096, 1)); /* Gap. */
    CHECK(mp_bootplan_can_store(&plan, BASE + 4 * 4096, 4096));
    CHECK(mp_bootplan_lock(&plan, BASE + 4 * 4096, 4096));
    CHECK(!mp_bootplan_can_store(&plan, BASE + 4 * 4096, 1));
    CHECK(mp_bootplan_can_store(&plan, BASE + 5 * 4096, 4096));
    uint64_t off = 0;
    CHECK(!mp_bootplan_slot(&plan, BASE + 5 * 4096, &off));
}

static void invalid(void) {
    mp_bootplan_image im = source(4096);
    mp_bootplan_pin pin = expected(4096);
    mp_bootplan out;
    CHECK(mp_bootplan_check(&pin, &im, SLIDE, NULL) == MP_BOOTPLAN_ARGUMENT);
    CHECK(mp_bootplan_check(NULL, &im, SLIDE, &out) == MP_BOOTPLAN_ARGUMENT);
    CHECK(mp_bootplan_check(&pin, NULL, SLIDE, &out) == MP_BOOTPLAN_ARGUMENT);
    CHECK(!mp_bootplan_can_fetch(NULL, START));
    CHECK(!mp_bootplan_can_store(NULL, START, 8));
    CHECK(!mp_bootplan_lock(NULL, START, 4096));
#define REJECT(change, reason) do { \
    im = source(4096); pin = expected(4096); uint64_t slide = SLIDE; \
    change; memset(&out, 0xa5, sizeof out); \
    CHECK(mp_bootplan_check(&pin, &im, slide, &out) == MP_BOOTPLAN_ ## reason); \
    CHECK(!out.count && !out.entry && !out.uuid[0] && !out.sha256[0] && \
          !out.segments[0].vmaddr && !mp_bootplan_can_fetch(&out, START + 1024) && \
          !mp_bootplan_can_store(&out, START + 4096, 8)); \
} while (0)
    REJECT(im.uuid[15] = 7, IDENTITY);
    REJECT(pin.sha256[31] = 9, IDENTITY);
    REJECT(pin.sha256[0] = im.sha256[0] = 0, IDENTITY);
    REJECT(pin.uuid[0] = im.uuid[0] = 0, IDENTITY);
    REJECT(pin.file_size--, IDENTITY);
    REJECT(pin.preferred_base += 4096, IDENTITY);
    REJECT(im.cputype = 7, IDENTITY);
    REJECT(im.cpusubtype = 0x80000002, IDENTITY);
    REJECT(im.platform = 2, IDENTITY);
    REJECT(im.filetype = 6, IDENTITY);
    REJECT(im.header_flags |= 0x20, IDENTITY);
    REJECT(im.header_flags = 0, IDENTITY);
    REJECT(im.header_flags |= UINT32_C(0x80000000), CACHE);
    REJECT(im.from_cache = 1, CACHE);
    REJECT(pin.cache_uuid[0] = 0, CACHE);
    REJECT(pin.cache_uuid[0] = 1, CACHE);
    REJECT(pin.cache_start = START + 4096, CACHE);
    REJECT(pin.cache_start = START - 4096, CACHE);
    REJECT(pin.cache_start = UINT64_MAX - 4095, CACHE);
    REJECT(pin.cache_size = 0, CACHE);
    REJECT(pin.cache_size++, CACHE);
    REJECT(slide = 1, SLIDE);
    REJECT(slide += 4096, SLIDE);
    REJECT(pin.max_slide++, SLIDE);
    REJECT(pin.max_slide = UINT64_MAX - 4095, SLIDE);
    REJECT(im.segments[2].vmaddr = UINT64_MAX - SLIDE - 4095, SLIDE);
    REJECT(pin.page_size = 0, LAYOUT);
    REJECT(im.count = 3, LIMIT);
    REJECT(im.count = MP_BOOTPLAN_SEGMENTS + 1, LIMIT);
    REJECT(im.file_size = pin.file_size = UINT64_MAX, LIMIT);
    REJECT(im.segments[1].vmsize = MP_BOOTPLAN_BYTES, LIMIT);
    REJECT(im.segments[1].flags = 0, LAYOUT);
    REJECT(im.segments[2].flags = 0x10, LAYOUT);
    REJECT(im.segments[2].vmaddr++, LAYOUT);
    REJECT(im.segments[1].vmsize = 0, LAYOUT);
    REJECT(im.segments[3].role = MP_BOOTPLAN_DATA, LAYOUT);
    REJECT(im.segments[0].maxprot = 7, ACCESS);
    REJECT(im.segments[1].initprot = 7, ACCESS);
    REJECT(im.segments[2].maxprot = 5, ACCESS);
    REJECT(im.segments[3].initprot = 3, ACCESS);
    REJECT(im.segments[1].flags = 0x11, ACCESS);
    REJECT(im.segments[0].flags = 0x10, ACCESS);
    REJECT(im.segments[2].fileoff = 0, OVERLAP);
    REJECT(im.segments[2].vmaddr = BASE + 4096, OVERLAP);
    REJECT(im.segments[1].fileoff++, FILE);
    REJECT(im.segments[2].filesize = 4097, FILE);
    REJECT(im.segments[3].fileoff = UINT64_MAX - 4095, FILE);
    REJECT(im.segments[1].filesize = 0, FILE);
    REJECT(im.text_addr += 4, ENTRY);
    REJECT(im.text_size = UINT64_MAX, ENTRY);
    REJECT(im.header_size = im.text_offset + 8, ENTRY);
    REJECT(im.entry = BASE + 1028 + 252, ENTRY);
    REJECT(im.entry++, ENTRY);
    REJECT(im.segments[0].filesize = 1024 + 255, ENTRY);
    REJECT(im.fixups_offset = 4096, FIXUPS);
    REJECT(im.fixups_offset++, FIXUPS);
    REJECT(im.fixups_size = 27, FIXUPS);
    REJECT(im.fixups_size = UINT64_MAX, FIXUPS);
#undef REJECT
}

int main(void) {
    exercise(4096);
    exercise(16384);
    multiple_ranges();
    invalid();
    puts("bootplan: independent pins, slide, provenance and one-way data lockdown passed");
    return 0;
}
