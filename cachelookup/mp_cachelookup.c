#include "mp_cachelookup.h"

#include <string.h>

/* Disk offsets for the same 552-byte header profile as cachemeta. */
enum {
    OLD_IMAGES = 24, DYLD_MH = 120, DYLD_ENTRY = 128,
    SUB_OFF = 392, SUB_COUNT = 396, IMAGES = 448, COUNT = 452,
    ROW = 32, R = 1, RX = 5, MACH = 32, SEG = 72, UUID = 24, ID = 24
};

static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t u64(const uint8_t *p) {
    return u32(p) | (uint64_t)u32(p + 4) << 32;
}

static int overlaps(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return a <= b ? b - a < n : a - b < m;
}

/* Names are opaque labels. No normalization, aliases, or path expansion. */
static int valid_name(const uint8_t *s, size_t n) {
    if (!s || n < 2 || n > MP_CACHELOOKUP_NAME || s[0] != '/') return 0;
    size_t component = 1;
    for (size_t i = 1; i <= n; ++i) {
        if (i != n && s[i] != '/') {
            if (s[i] < 33 || s[i] > 126 || s[i] == '\\') return 0;
            continue;
        }
        size_t length = i - component;
        if (!length || (length == 1 && s[component] == '.') ||
            (length == 2 && !memcmp(s + component, "..", 2))) return 0;
        component = i + 1;
    }
    return 1;
}

/* cachemeta establishes that each mapping is file-backed and disjoint. */
static const mp_cachemeta_mapping *rx(const mp_cachemeta_report *r, uint64_t a, uint64_t n) {
    for (size_t i = 0; i < r->mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &r->mappings[i];
        if (m->init_prot == RX && a >= m->address && a - m->address < m->size &&
            n <= m->size - (a - m->address)) return m;
    }
    return NULL;
}

typedef struct {
    uint64_t address, size;
    size_t path, length;
    uint8_t uuid[16];
} checked_row;

/* The fixture fixes the command order and derives the sole variable
 * command size from the bounded path. No pointer follows an unchecked size. */
static int dylib(const uint8_t *h, uint64_t off, uint64_t available,
                 const uint8_t *name, checked_row *row) {
    const size_t id_size = (ID + row->length + 1 + 7) & ~(size_t)7;
    const size_t commands = SEG + UUID + id_size;
    if (available < MACH + commands || u32(h) != 0xfeedfacfu ||
        u32(h + 4) != 0x0100000cu || u32(h + 8) || u32(h + 12) != 6 ||
        u32(h + 16) != 3 || u32(h + 20) != commands ||
        u32(h + 24) != 0x80000000u || u32(h + 28)) return 0;

    static const char text[16] = "__TEXT";
    const uint8_t *seg = h + MACH, *uuid = seg + SEG, *id = uuid + UUID;
    const uint64_t size = u64(seg + 32);
    if (u32(seg) != 0x19 || u32(seg + 4) != SEG || memcmp(seg + 8, text, 16) ||
        u64(seg + 24) != row->address || size < MACH + commands || size > available ||
        u64(seg + 40) != off || u64(seg + 48) != size ||
        u32(seg + 56) != RX || u32(seg + 60) != RX || u64(seg + 64)) return 0;

    const uint8_t zero[16] = {0};
    if (u32(uuid) != 0x1b || u32(uuid + 4) != UUID || !memcmp(uuid + 8, zero, 16) ||
        u32(id) != 0x0d || u32(id + 4) != id_size || u32(id + 8) != ID ||
        memcmp(id + ID, name, row->length + 1)) return 0;
    row->size = size;
    memcpy(row->uuid, uuid + 8, 16);
    return 1;
}

mp_cachelookup_status mp_cachelookup_find(const mp_cachemeta_file *files, size_t count,
                                         const mp_cachemeta_target *target,
                                         const char *name, size_t name_size,
                                         mp_cachelookup_result *out) {
    if (!out) return MP_CACHELOOKUP_ARGUMENT;
    *out = (mp_cachelookup_result){0};
    if (!files || !count || !target || !valid_name((const uint8_t *)name, name_size))
        return MP_CACHELOOKUP_ARGUMENT;
    mp_cachemeta_report report;
    if (mp_cachemeta_check(files, count, target, &report) != MP_CACHEMETA_OK ||
        target->cpu != MP_CACHEMETA_ARM64) return MP_CACHELOOKUP_CACHE;

    /* Keep every header and index in an R-only first mapping. A dylib must
     * occupy a separate RX mapping, never another member's metadata. */
    for (size_t i = 0; i < report.mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &report.mappings[i];
        if (!m->file_offset && m->init_prot != R) return MP_CACHELOOKUP_CACHE;
    }
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *h = files[i].bytes;
        if (u64(h + OLD_IMAGES) || (i && u64(h + IMAGES))) return MP_CACHELOOKUP_TABLE;
    }
    const uint8_t *main = files[0].bytes;
    const uint32_t table = u32(main + IMAGES), total = u32(main + COUNT);
    if (!total && !table) return MP_CACHELOOKUP_NOT_FOUND;
    const uint64_t limit = report.mappings[0].size;
    const uint64_t meta_end = u32(main + SUB_COUNT)
        ? (uint64_t)u32(main + SUB_OFF) + u32(main + SUB_COUNT) * 56
        : 552 + u32(main + 20) * 32;
    if (!total || total > MP_CACHELOOKUP_IMAGES || table < meta_end || (table & 7) ||
        table > limit || total * ROW > limit - table) return MP_CACHELOOKUP_TABLE;

    /* Reserve an optional loader mapping, without claiming its identity.
     * Use mp_cachemeta_check_dyld separately for the restart preflight. */
    const uint64_t mh = u64(main + DYLD_MH), entry = u64(main + DYLD_ENTRY);
    const mp_cachemeta_mapping *loader = NULL;
    if (mh || entry) {
        loader = rx(&report, mh, MACH);
        if (!loader || loader != rx(&report, entry, 4)) return MP_CACHELOOKUP_CACHE;
    }

    checked_row rows[MP_CACHELOOKUP_IMAGES];
    mp_cachelookup_result result = {0};
    for (size_t i = 0; i < total; ++i) {
        const uint8_t *record = main + table + i * ROW;
        checked_row *row = &rows[i];
        row->address = u64(record);
        row->path = u32(record + 24);
        if (u32(record + 28)) return MP_CACHELOOKUP_TABLE;
        if (row->path < table + total * ROW || row->path >= limit) return MP_CACHELOOKUP_PATH;
        const uint8_t *path = main + row->path;
        size_t room = (size_t)limit - row->path;
        if (room > MP_CACHELOOKUP_NAME + 1) room = MP_CACHELOOKUP_NAME + 1;
        const uint8_t *end = memchr(path, 0, room);
        if (!end || !valid_name(path, (size_t)(end - path))) return MP_CACHELOOKUP_PATH;
        row->length = (size_t)(end - path);

        const mp_cachemeta_mapping *m = rx(&report, row->address, MACH);
        if (!m || (row->address & 7)) return MP_CACHELOOKUP_IMAGE;
        if (m == loader) return MP_CACHELOOKUP_OVERLAP;
        const uint64_t delta = row->address - m->address, off = m->file_offset + delta;
        const uint8_t *image = files[m->file_index].bytes + off;
        if (!dylib(image, off, m->size - delta, path, row)) return MP_CACHELOOKUP_IMAGE;
        for (size_t j = 0; j < i; ++j) {
            const checked_row *other = &rows[j];
            if (overlaps(row->path, row->length + 1, other->path, other->length + 1) ||
                overlaps(row->address, row->size, other->address, other->size) ||
                !memcmp(row->uuid, other->uuid, 16) ||
                (row->length == other->length && !memcmp(path, main + other->path, row->length)))
                return MP_CACHELOOKUP_OVERLAP;
        }
        if (row->length == name_size && !memcmp(path, name, name_size)) {
            result = (mp_cachelookup_result){i, m->file_index, row->address, off, {0}};
            memcpy(result.uuid, row->uuid, 16);
        }
    }
    /* Never publish a match until every row, including later rows, passes. */
    if (!result.header_address) return MP_CACHELOOKUP_NOT_FOUND;
    *out = result;
    return MP_CACHELOOKUP_OK;
}
