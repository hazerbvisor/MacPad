#include "mp_cachemeta.h"

#include <string.h>

/* Offsets in a single byte-defined, little-endian test profile. No C ABI
 * casts, pointers into caller data in the result, or interpretation of code. */
enum {
    HEADER = 552, MAP = 32, CHILD = 56,
    MAP_OFF = 16, MAP_COUNT = 20, UUID = 88, TYPE = 104, PLATFORM = 216,
    FLAGS = 220, REGION = 224, REGION_SIZE = 232, SLIDE_MAP_OFF = 312,
    SLIDE_MAP_COUNT = 316, CHILD_OFF = 392, CHILD_COUNT = 396, SUBTYPE = 456
};

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p) {
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static int span(uint64_t capacity, uint64_t start, uint64_t size) {
    return start <= capacity && size <= capacity - start;
}

/* The parent and each child declare the same synthetic region. The child's
 * first mapping, not the region base, must reflect its advertised VM offset. */
static mp_cachemeta_status inspect(const mp_cachemeta_file *files, size_t count,
                                   const mp_cachemeta_target *target,
                                   mp_cachemeta_report *r) {
    const uint8_t nil[16] = {0};
    if (!files || !count || !target) return MP_CACHEMETA_ARGUMENT;
    if (count > MP_CACHEMETA_FILES) return MP_CACHEMETA_LIMIT;
    if (target->cpu != MP_CACHEMETA_ARM64 && target->cpu != MP_CACHEMETA_ARM64E)
        return MP_CACHEMETA_CPU;
    const char *magic = target->cpu == MP_CACHEMETA_ARM64 ? "dyld_v1   arm64" : "dyld_v1  arm64e";
    if (target->type > 2 || target->subtype > (target->type == 2 ? 1u : 0u))
        return MP_CACHEMETA_FAMILY;

    const uint8_t *children = NULL;
    uint64_t base = 0, size = 0, previous_end = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = files[i].bytes;
        const size_t n = files[i].size;
        if (!p) return MP_CACHEMETA_ARGUMENT;
        if (n > MP_CACHEMETA_BYTES) return MP_CACHEMETA_LIMIT;
        if (n < HEADER || le32(p + MAP_OFF) != HEADER ||
            le32(p + SLIDE_MAP_OFF) || le32(p + SLIDE_MAP_COUNT))
            return MP_CACHEMETA_HEADER;
        if (memcmp(p, magic, 16)) return MP_CACHEMETA_CPU;
        if (le32(p + PLATFORM) != 1 || (le32(p + FLAGS) & (1u << 9)) ||
            le64(p + TYPE) != target->type || le32(p + SUBTYPE) != target->subtype)
            return MP_CACHEMETA_FAMILY;

        const uint32_t maps = le32(p + MAP_COUNT), subs = le32(p + CHILD_COUNT);
        const uint32_t off = le32(p + CHILD_OFF);
        if (maps > MP_CACHEMETA_MAPS_PER_FILE || subs >= MP_CACHEMETA_FILES)
            return MP_CACHEMETA_LIMIT;
        if (!maps || !span(n, HEADER, maps * MAP)) return MP_CACHEMETA_HEADER;
        if (subs != (i == 0 ? count - 1 : 0) ||
            (!subs && off) || (subs && (off < HEADER + maps * MAP || (off & 7) ||
                                        !span(n, off, subs * CHILD))))
            return MP_CACHEMETA_SPLIT;

        uint64_t expected = 0;
        const uint8_t *id = target->uuid;
        if (!i) {
            base = le64(p + REGION);
            size = le64(p + REGION_SIZE);
            if (size > MP_CACHEMETA_REGION) return MP_CACHEMETA_LIMIT;
            if (!base || !size || size > UINT64_MAX - base) return MP_CACHEMETA_MAPPING;
            if (subs) children = p + off;
        } else {
            if (le64(p + REGION) != base || le64(p + REGION_SIZE) != size)
                return MP_CACHEMETA_SPLIT;
            /* Parent table was bounded before this loop could reach a child. */
            id = children + (i - 1) * CHILD;
            expected = le64(id + 16);
            if (!expected || expected >= size || id[24] != '.' || !id[25] ||
                !memchr(id + 24, 0, 32)) return MP_CACHEMETA_SPLIT;
        }
        if (!memcmp(p + UUID, nil, 16) || memcmp(p + UUID, id, 16))
            return MP_CACHEMETA_UUID;
        for (size_t j = 0; j < i; ++j)
            if (!memcmp(p + UUID, r->uuids[j], 16)) return MP_CACHEMETA_UUID;
        memcpy(r->uuids[i], p + UUID, 16);

        uint64_t file_end = 0;
        for (uint32_t j = 0; j < maps; ++j) {
            const uint8_t *m = p + HEADER + j * MAP;
            const uint64_t addr = le64(m), len = le64(m + 8), start = le64(m + 16);
            const uint32_t max = le32(m + 24), init = le32(m + 28);
            if (!len || start != file_end || !span(n, start, len) ||
                addr < base || !span(size, addr - base, len) || addr < previous_end ||
                (max != 1 && max != 3 && max != 5) || !(init & 1) || (init & ~max))
                return MP_CACHEMETA_MAPPING;
            if (j == 0) {
                if (addr - base != expected) return MP_CACHEMETA_SPLIT;
                if (len < HEADER + maps * MAP || (subs && !span(len, off, subs * CHILD)))
                    return MP_CACHEMETA_MAPPING;
            }
            r->mappings[r->mapping_count++] = (mp_cachemeta_mapping){addr, len, start, i};
            file_end = start + len;
            previous_end = addr + len;
        }
    }
    r->file_count = count;
    return MP_CACHEMETA_OK;
}

mp_cachemeta_status mp_cachemeta_check(const mp_cachemeta_file *files, size_t count,
                                      const mp_cachemeta_target *target,
                                      mp_cachemeta_report *out) {
    if (!out) return MP_CACHEMETA_ARGUMENT;
    *out = (mp_cachemeta_report){0};
    const mp_cachemeta_status status = inspect(files, count, target, out);
    if (status != MP_CACHEMETA_OK) *out = (mp_cachemeta_report){0};
    return status;
}

int mp_cachemeta_locate(const mp_cachemeta_report *r, uint64_t address, uint64_t length,
                        size_t *file_index, uint64_t *offset) {
    if (!r || !file_index || !offset || !length || r->file_count > MP_CACHEMETA_FILES ||
        r->mapping_count > r->file_count * MP_CACHEMETA_MAPS_PER_FILE) return 0;
    for (size_t i = 0; i < r->mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &r->mappings[i];
        if (address < m->address || !span(m->size, address - m->address, length)) continue;
        *file_index = m->file_index;
        *offset = m->file_offset + (address - m->address);
        return 1;
    }
    return 0;
}
