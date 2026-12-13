#include "mp_fixture.h"
#include "mp_macho.h"
#include <string.h>

static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i != 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static void put64(uint8_t *p, uint64_t value) {
    put32(p, (uint32_t)value);
    put32(p + 4, (uint32_t)(value >> 32));
}

static void segment(uint8_t *p, int text, size_t size) {
    const uint32_t off = text ? 0u : MP_MACHO_PAGE_SIZE;
    const uint32_t section_off = text ? (uint32_t)(MP_FIXTURE_ENTRY - MP_FIXTURE_TEXT_BASE) : off;
    put32(p, 0x19);
    put32(p + 4, 152);
    memcpy(p + 8, text ? "__TEXT" : "__DATA", 6);
    put64(p + 24, text ? MP_FIXTURE_TEXT_BASE : MP_FIXTURE_DATA);
    put64(p + 32, MP_MACHO_PAGE_SIZE);
    put64(p + 40, off);
    put64(p + 48, text ? MP_MACHO_PAGE_SIZE : size);
    put32(p + 56, text ? 5 : 3);
    put32(p + 60, text ? 5 : 3);
    put32(p + 64, 1);
    uint8_t *s = p + 72;
    memcpy(s, text ? "__text" : "__data", 6);
    memcpy(s + 16, p + 8, 16);
    put64(s + 32, text ? MP_FIXTURE_ENTRY : MP_FIXTURE_DATA);
    put64(s + 40, size);
    put32(s + 48, section_off);
    put32(s + 52, 2);
    put32(s + 64, text ? UINT32_C(0x80000400) : 0);
}

size_t mp_fixture_build(uint8_t *dst, size_t capacity,
                        const uint32_t *words, size_t word_count,
                        const uint8_t *data, size_t data_size) {
    const size_t entry = (size_t)(MP_FIXTURE_ENTRY - MP_FIXTURE_TEXT_BASE);
    if (!dst || !words || !word_count || (!data && data_size) ||
        word_count > (MP_MACHO_PAGE_SIZE - entry) / 4 ||
        data_size > MP_MACHO_PAGE_SIZE || capacity < MP_MACHO_PAGE_SIZE + data_size)
        return 0;

    size_t size = MP_MACHO_PAGE_SIZE + data_size;
    memset(dst, 0, size);
    put32(dst, UINT32_C(0xfeedfacf)); /* MH_MAGIC_64 */
    put32(dst + 4, UINT32_C(0x0100000c)); /* CPU_TYPE_ARM64 */
    put32(dst + 12, 2); /* MH_EXECUTE */
    put32(dst + 16, 4);
    put32(dst + 20, 352);
    segment(dst + 32, 1, word_count * 4);
    segment(dst + 184, 0, data_size);
    put32(dst + 336, UINT32_C(0x80000028)); /* LC_MAIN */
    put32(dst + 340, 24);
    put64(dst + 344, entry);
    put32(dst + 360, 0x32); /* LC_BUILD_VERSION */
    put32(dst + 364, 24);
    put32(dst + 368, 1); /* PLATFORM_MACOS */
    put32(dst + 372, 11u << 16);
    put32(dst + 376, 11u << 16);
    for (size_t i = 0; i < word_count; i++) put32(dst + entry + i * 4, words[i]);
    if (data_size) memcpy(dst + MP_MACHO_PAGE_SIZE, data, data_size);
    return size;
}
