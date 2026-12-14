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
            r->mappings[r->mapping_count++] = (mp_cachemeta_mapping){addr, len, start, i, init};
            file_end = start + len;
            previous_end = addr + len;
        }
    }
    r->region_size = size;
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

static const mp_cachemeta_mapping *mapping_for(const mp_cachemeta_report *r,
                                              uint64_t address, uint64_t length) {
    if (!r || !length || r->file_count > MP_CACHEMETA_FILES ||
        r->mapping_count > r->file_count * MP_CACHEMETA_MAPS_PER_FILE) return NULL;
    for (size_t i = 0; i < r->mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &r->mappings[i];
        if (address >= m->address && span(m->size, address - m->address, length))
            return m;
    }
    return NULL;
}

int mp_cachemeta_locate(const mp_cachemeta_report *r, uint64_t address, uint64_t length,
                        size_t *file_index, uint64_t *offset) {
    if (!file_index || !offset) return 0;
    const mp_cachemeta_mapping *m = mapping_for(r, address, length);
    if (!m) return 0;
    *file_index = m->file_index;
    *offset = m->file_offset + (address - m->address);
    return 1;
}

/* Narrow, self-authored in-cache image profile. The complete command area
 * must fit one immutable RX mapping before we read even the first command. */
enum {
    IN_CACHE_MH = 120, IN_CACHE_ENTRY = 128, MAX_SLIDE = 240, PAGE = 4096,
    MH_SIZE = 32, ID_SIZE = 32, UUID_SIZE = 24, SEG_SIZE = 72 + 80,
    COMMAND_BYTES = ID_SIZE + UUID_SIZE + SEG_SIZE, RX = 5
};

static mp_cachemeta_status dyld_commands(const uint8_t *h, const uint8_t *expected_uuid,
                                        const uint8_t **segment) {
    if (le32(h) != 0xfeedfacfu || le32(h + 12) != 7 || le32(h + 16) != 3 ||
        le32(h + 20) != COMMAND_BYTES || le32(h + 24) || le32(h + 28))
        return MP_CACHEMETA_DYLD_IMAGE;
    if (le32(h + 4) != 0x0100000cu || le32(h + 8)) return MP_CACHEMETA_CPU;
    const uint8_t nil[16] = {0};
    int uuid_seen = 0, id_seen = 0;
    for (size_t off = MH_SIZE; off < MH_SIZE + COMMAND_BYTES; ) {
        const uint8_t *p = h + off;
        const size_t left = MH_SIZE + COMMAND_BYTES - off;
        if (left < 8) return MP_CACHEMETA_DYLD_IMAGE;
        const uint32_t n = le32(p + 4);
        if (n > left) return MP_CACHEMETA_DYLD_IMAGE;
        switch (le32(p)) {
        case 0x19: /* LC_SEGMENT_64 with a single section */
            if (n != SEG_SIZE || *segment) return MP_CACHEMETA_DYLD_IMAGE;
            *segment = p;
            break;
        case 0x1b: /* LC_UUID */
            if (n != UUID_SIZE || uuid_seen) return MP_CACHEMETA_DYLD_IMAGE;
            if (!memcmp(p + 8, nil, 16) || memcmp(p + 8, expected_uuid, 16))
                return MP_CACHEMETA_DYLD_UUID;
            uuid_seen = 1;
            break;
        case 0x0f: /* LC_ID_DYLINKER; inert label, never opened */
            if (n != ID_SIZE || id_seen || le32(p + 8) != 12 ||
                memcmp(p + 12, "/usr/lib/dyld", sizeof "/usr/lib/dyld"))
                return MP_CACHEMETA_DYLD_IMAGE;
            id_seen = 1;
            break;
        default:
            return MP_CACHEMETA_DYLD_IMAGE;
        }
        off += n; /* All accepted command sizes are positive multiples of 8. */
    }
    return *segment && uuid_seen && id_seen ? MP_CACHEMETA_OK : MP_CACHEMETA_DYLD_IMAGE;
}

mp_cachemeta_status mp_cachemeta_check_dyld(const mp_cachemeta_file *files, size_t count,
                                           const mp_cachemeta_target *target,
                                           const mp_cachemeta_bootstrap *bootstrap,
                                           mp_cachemeta_handoff *out) {
    if (!out) return MP_CACHEMETA_ARGUMENT;
    *out = (mp_cachemeta_handoff){0};
    if (!bootstrap) return MP_CACHEMETA_ARGUMENT;
    mp_cachemeta_report r;
    mp_cachemeta_status status = mp_cachemeta_check(files, count, target, &r);
    if (status != MP_CACHEMETA_OK) return status;
    if (target->cpu != MP_CACHEMETA_ARM64) return MP_CACHEMETA_CPU;
    const uint8_t *p = files[0].bytes;
    const uint64_t base = le64(p + REGION), size = le64(p + REGION_SIZE);
    const uint64_t slide = bootstrap->slide, limit = le64(p + MAX_SLIDE);
    if (base != bootstrap->region_base || (base % PAGE)) return MP_CACHEMETA_MAPPING;
    /* inspect() already proved base + size fits. Cover all mappings, not
     * just the chosen instruction, across the entire declared slide range. */
    if (limit > MP_CACHEMETA_REGION || slide > limit || (slide % PAGE) ||
        (limit % PAGE) || limit > UINT64_MAX - (base + size))
        return MP_CACHEMETA_SLIDE;

    const uint64_t mh = le64(p + IN_CACHE_MH), entry = le64(p + IN_CACHE_ENTRY);
    if (!mh && !entry) return MP_CACHEMETA_NO_DYLD;
    const mp_cachemeta_mapping *m = mapping_for(&r, mh, MH_SIZE + COMMAND_BYTES);
    if (!m || (mh % PAGE) || m->init_prot != RX) return MP_CACHEMETA_DYLD_IMAGE;
    const uint64_t file_off = m->file_offset + (mh - m->address);
    const uint8_t *member = files[m->file_index].bytes;
    const uint64_t meta_end = le32(member + CHILD_COUNT)
        ? (uint64_t)le32(member + CHILD_OFF) + le32(member + CHILD_COUNT) * CHILD
        : HEADER + le32(member + MAP_COUNT) * MAP;
    if (file_off < meta_end) return MP_CACHEMETA_DYLD_IMAGE;
    const uint8_t *seg = NULL;
    status = dyld_commands(member + file_off, bootstrap->image_uuid, &seg);
    if (status != MP_CACHEMETA_OK) return status;

    const uint64_t len = le64(seg + 32);
    static const char text[16] = "__TEXT", code[16] = "__text";
    if (memcmp(seg + 8, text, 16) || le64(seg + 24) != mh || le64(seg + 40) != file_off ||
        len != le64(seg + 48) || mapping_for(&r, mh, len) != m ||
        le32(seg + 56) != RX || le32(seg + 60) != RX || le32(seg + 64) != 1 ||
        le32(seg + 68)) return MP_CACHEMETA_DYLD_IMAGE;

    const uint8_t *s = seg + 72;
    const uint64_t addr = le64(s + 32), n = le64(s + 40);
    if (memcmp(s, code, 16) || memcmp(s + 16, text, 16) ||
        addr < mh + MH_SIZE + COMMAND_BYTES || (addr & 3) || !n || (n & 3) ||
        !span(len, addr - mh, n) || le32(s + 48) != file_off + (addr - mh) ||
        le32(s + 52) != 2 || le64(s + 56) || le32(s + 64) != 0x80000400u ||
        le64(s + 68) || le32(s + 76)) return MP_CACHEMETA_DYLD_IMAGE;
    if ((entry & 3) || entry < addr || !span(n, entry - addr, 4))
        return MP_CACHEMETA_DYLD_ENTRY;

    *out = (mp_cachemeta_handoff){m->file_index, file_off, file_off + (entry - mh),
                                  mh + slide, entry + slide, addr + slide, n};
    return MP_CACHEMETA_OK;
}
