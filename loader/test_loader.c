#include "mp_fixture.h"
#include "mp_macho.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Offsets here are intentionally independent of the reader and writer. */
static const uint32_t program[] = {UINT32_C(0xd503201f), UINT32_C(0xd65f03c0)};
static const uint8_t message[] = {'p','i','n','g'};
static uint8_t storage[MP_FIXTURE_CAPACITY + 1];

static void reject(const uint8_t *bytes, size_t size) {
    mp_macho_image image;
    memset(&image, 0x77, sizeof image);
    mp_macho_status status = mp_macho_parse(bytes, size, &image);
    assert(status != MP_MACHO_OK);
    assert(mp_macho_strerror(status)[0]);
    assert(!image.segment_count && !image.entry && !image.entry_offset);
}

int main(void) {
    uint8_t *b = storage + 1; /* Input deliberately not host-aligned. */
    mp_macho_image image;
    size_t size = mp_fixture_build(b, MP_FIXTURE_CAPACITY, program, 2,
                                   message, sizeof message);
    assert(size == 16388);
    assert(mp_macho_parse(b, size, &image) == MP_MACHO_OK);
    assert(image.entry == MP_FIXTURE_ENTRY && image.entry_offset == 512);
    assert(image.segment_count == 2 && image.min_macos == 0xb0000);
    const mp_macho_segment *text = &image.segments[0], *data = &image.segments[1];
    assert(!strcmp(text->name, "__TEXT") && text->vmaddr == MP_FIXTURE_TEXT_BASE);
    assert(text->initprot == 5 && text->filesize == 16384);
    assert(text->section_size == 8 && text->section_addr == image.entry);
    assert(!memcmp(b + text->section_offset, "\x1f\x20\x03\xd5\xc0\x03\x5f\xd6", 8));
    assert(!strcmp(data->name, "__DATA") && data->vmaddr == MP_FIXTURE_DATA);
    assert(data->initprot == 3 && data->vmsize == 16384);
    assert(data->section_size == sizeof message);
    assert(!memcmp(b + data->section_offset, message, sizeof message));

    for (size_t i = 0; i < size; ++i) reject(b, i);
    reject(b, size + 1);
    reject(NULL, size);
    assert(mp_macho_parse(b, size, NULL) == MP_MACHO_INVALID);

    const struct mutation {size_t off; uint8_t value;} bad[] = {
        {0, 0}, {4, 7}, {8, 2}, {12, 1}, {16, 255}, {23, 255},
        {32, 0}, {36, 0}, {36, 151}, {39, 128}, {40, 0},
        {56, 1}, {63, 255}, {66, 1}, {79, 255}, {87, 255},
        {88, 7}, {92, 7}, {96, 2}, {104, 0}, {120, 0}, {136, 8},
        {151, 255}, {153, 0}, {156, 64}, {160, 1}, {169, 0},
        {209, 0}, {225, 0}, {232, 8}, {244, 5},
        {296, 8}, {336, 0x32}, {340, 16}, {344, 1}, {344, 8}, {345, 0},
        {351, 255}, {352, 1}, {360, 1}, {368, 2}, {374, 12}, {380, 1}
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        uint8_t old = b[bad[i].off];
        assert(old != bad[i].value);
        b[bad[i].off] = bad[i].value;
        reject(b, size);
        b[bad[i].off] = old;
    }
    b[344] = 4;
    assert(mp_macho_parse(b, size, &image) == MP_MACHO_OK);
    assert(image.entry == MP_FIXTURE_ENTRY + 4);

    assert(!mp_fixture_build(NULL, size, program, 2, NULL, 0));
    assert(!mp_fixture_build(b, size, NULL, 2, NULL, 0));
    assert(!mp_fixture_build(b, size, program, 0, NULL, 0));
    assert(!mp_fixture_build(b, size, program, SIZE_MAX, NULL, 0));
    assert(!mp_fixture_build(b, size, program, 2, NULL, 1));
    assert(!mp_fixture_build(b, size, program, 2, message, SIZE_MAX));
    assert(!mp_fixture_build(b, size - 1, program, 2, message, sizeof message));
    size = mp_fixture_build(b, MP_FIXTURE_CAPACITY, program, 2, NULL, 0);
    assert(size == 16384 && mp_macho_parse(b, size, &image) == MP_MACHO_OK);
    assert(!image.segments[1].filesize);
    printf("loader: passed metadata, builder limits, 16388 truncated inputs and %zu malformed headers\n",
           sizeof bad / sizeof bad[0]);
    return 0;
}
