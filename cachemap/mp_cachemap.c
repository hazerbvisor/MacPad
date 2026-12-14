#include "mp_cachemap.h"
#include "../cachelookup/mp_cachelookup.h"

#include <stdlib.h>
#include <string.h>

enum { PAGE = MP_CACHEMAP_CONFIG_BYTES, R = 1, RW = 3, RX = 5, SHARED_REGION_CHECK = 294,
       BAD_ADDRESS = 14, DYNAMIC_OFFSET = 496, DYNAMIC_MAX = 504 };
#define CARRY UINT32_C(0x20000000)

struct mp_cachemap {
    mp_cachemap_info info;
    mp_cachemeta_report meta; /* Unslid; only the transfer boundary removes the slide. */
    uint64_t slide;
    size_t offsets[MP_CACHEMETA_FILES];
    size_t config_offset;
    uint8_t storage[]; /* Private member bytes + an optional read-only page. */
};

static int overlap(mp_cachemeta_file left, mp_cachemeta_file right) {
    const uintptr_t a = (uintptr_t)left.bytes, b = (uintptr_t)right.bytes;
    return a <= b ? b - a < left.size : a - b < right.size;
}

/* Exact comparison is affordable for the small authored fixtures. A UUID
 * match alone must not admit changed code, index, data or ignored bytes.
 * Reject self-comparison even when a caller supplies two descriptor arrays. */
static int pinned(const mp_cachemeta_file *files, const mp_cachemap_pin *p) {
    for (size_t i = 0; i < p->count; ++i) {
        const mp_cachemeta_file expected = p->reference[i];
        if (!expected.bytes || expected.size != files[i].size) return 0;
        for (size_t j = 0; j < p->count; ++j)
            if (overlap(expected, files[j])) return 0;
        if (memcmp(expected.bytes, files[i].bytes, expected.size)) return 0;
    }
    return 1;
}

static mp_cachemap_status validate(const mp_cachemeta_file *files, size_t count,
                                   const mp_cachemap_pin *p, mp_cachemeta_report *r,
                                   mp_cachemap_info *info) {
    if (!files || !p || !p->reference || !p->name || !count || p->count != count)
        return MP_CACHEMAP_ARGUMENT;
    if (mp_cachemeta_check(files, count, &p->cache, r) != MP_CACHEMETA_OK ||
        p->cache.cpu != MP_CACHEMETA_ARM64) return MP_CACHEMAP_MEMBERS;
    if (!pinned(files, p)) return MP_CACHEMAP_IDENTITY;
    if (mp_cachemeta_check_dyld(files, count, &p->cache, &p->bootstrap,
                                 &info->loader) != MP_CACHEMETA_OK) return MP_CACHEMAP_LOADER;

    /* check_dyld already checked slide alignment at 4 KiB and representability
     * of base + size + maxSlide. This mapper is strictly 16 KiB. */
    const uint64_t slide = p->bootstrap.slide;
    if ((slide | p->start | p->size) % PAGE ||
        p->start != r->mappings[0].address + slide || p->size != r->region_size)
        return MP_CACHEMAP_LAYOUT;
    for (size_t i = 0; i < r->mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &r->mappings[i];
        if ((m->address | m->size | m->file_offset) % PAGE ||
            (!m->file_offset && m->init_prot != R)) return MP_CACHEMAP_LAYOUT;
    }

    mp_cachelookup_result image;
    if (mp_cachelookup_find(files, count, &p->cache, p->name, p->name_size, &image)
            != MP_CACHELOOKUP_OK || memcmp(image.uuid, p->image_uuid, 16))
        return MP_CACHEMAP_DEPENDENCY;
    /* Keep member, loader and selected dependency identities distinct. */
    if (!memcmp(p->bootstrap.image_uuid, image.uuid, 16)) return MP_CACHEMAP_IDENTITY;
    for (size_t i = 0; i < count; ++i) {
        if (!memcmp(r->uuids[i], p->bootstrap.image_uuid, 16) ||
            !memcmp(r->uuids[i], image.uuid, 16)) return MP_CACHEMAP_IDENTITY;
    }
    info->start = p->start;
    info->size = p->size;
    info->image_va = image.header_address + slide;
    return MP_CACHEMAP_OK;
}

static uint64_t get64(const uint8_t *p) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)p[i] << (i * 8);
    return value;
}

/* Validate the pinned, page-aligned header declaration even when the caller
 * omits the page. A missing required page never silently becomes a hole. */
static mp_cachemap_status config(const mp_cachemeta_file *files, const mp_cachemap_pin *p,
                                 const mp_cachemeta_report *r, uint64_t address,
                                 mp_cachemeta_file page, mp_cachemap_info *info) {
    if (files[0].size < DYNAMIC_MAX + 8) return MP_CACHEMAP_LAYOUT;
    const uint64_t offset = get64(files[0].bytes + DYNAMIC_OFFSET);
    const uint64_t size = get64(files[0].bytes + DYNAMIC_MAX);
    const mp_cachemeta_file expected = p->config_reference;
    if (!offset && !size && !address && !page.bytes && !page.size &&
        !expected.bytes && !expected.size) return MP_CACHEMAP_OK;
    if (!page.bytes || page.size != PAGE || !expected.bytes || expected.size != PAGE)
        return MP_CACHEMAP_ARGUMENT;
    if (!offset || offset % PAGE || size != PAGE || offset >= p->size ||
        p->size - offset < PAGE || p->bootstrap.region_base + offset != address)
        return MP_CACHEMAP_LAYOUT;
    /* validate() has bounded both the unslid region and its final slide. */
    for (size_t i = 0; i < r->mapping_count; ++i) {
        const mp_cachemeta_mapping *m = &r->mappings[i];
        if (address < m->address + m->size && m->address < address + PAGE)
            return MP_CACHEMAP_LAYOUT;
    }
    for (size_t i = 0; i < p->count; ++i)
        if (overlap(expected, files[i]) || overlap(expected, p->reference[i]) ||
            overlap(page, files[i]) || overlap(page, p->reference[i]))
            return MP_CACHEMAP_IDENTITY;
    if (overlap(page, expected) || memcmp(page.bytes, expected.bytes, PAGE))
        return MP_CACHEMAP_IDENTITY;
    info->config_va = p->start + offset;
    return MP_CACHEMAP_OK;
}

static mp_cachemap_status open_snapshot(mp_cachemap **out, const mp_cachemeta_file *files,
                                        size_t count, const mp_cachemap_pin *pin,
                                        uint64_t address, mp_cachemeta_file page) {
    if (!out || *out) return MP_CACHEMAP_ARGUMENT;
    mp_cachemeta_report report;
    mp_cachemap_info info = {0};
    mp_cachemap_status status = validate(files, count, pin, &report, &info);
    if (status != MP_CACHEMAP_OK) return status;

    status = config(files, pin, &report, address, page, &info);
    if (status != MP_CACHEMAP_OK) return status;

    /* One allocation per task: no partially constructed member set. File
     * lengths have already passed the per-member cap in cachemeta. */
    size_t bytes = sizeof(mp_cachemap) + page.size;
    for (size_t i = 0; i < count; ++i) {
        if (files[i].size > SIZE_MAX - bytes) return MP_CACHEMAP_ALLOCATION;
        bytes += files[i].size;
    }
    mp_cachemap *map = malloc(bytes);
    if (!map) return MP_CACHEMAP_ALLOCATION;
    *map = (mp_cachemap){ .info = info, .meta = report, .slide = pin->bootstrap.slide };
    size_t cursor = 0;
    for (size_t i = 0; i < count; ++i) {
        map->offsets[i] = cursor;
        memcpy(map->storage + cursor, files[i].bytes, files[i].size);
        cursor += files[i].size;
    }
    if (page.size) {
        map->config_offset = cursor;
        memcpy(map->storage + cursor, page.bytes, page.size);
    }
    *out = map;
    return MP_CACHEMAP_OK;
}

mp_cachemap_status mp_cachemap_open(mp_cachemap **out, const mp_cachemeta_file *files,
                                    size_t count, const mp_cachemap_pin *pin) {
    return open_snapshot(out, files, count, pin, 0, (mp_cachemeta_file){0});
}

mp_cachemap_status mp_cachemap_open_configured(mp_cachemap **out, const mp_cachemeta_file *files,
                                               size_t count, const mp_cachemap_pin *pin,
                                               uint64_t address, mp_cachemeta_file page) {
    if (!address || !page.bytes || page.size != PAGE) return MP_CACHEMAP_ARGUMENT;
    return open_snapshot(out, files, count, pin, address, page);
}

void mp_cachemap_close(mp_cachemap **map) {
    if (!map || !*map) return;
    free(*map);
    *map = NULL;
}

int mp_cachemap_describe(const mp_cachemap *map, mp_cachemap_info *out) {
    if (!map || !out) return 0;
    *out = map->info;
    return 1;
}

/* The validated metadata is sorted, disjoint and file-backed. Never join
 * adjacent regions, fill a gap, or treat a virtual address as a pointer. */
static uint8_t *transfer(mp_cachemap *map, uint64_t address, size_t size, uint32_t access) {
    if (!map || !size || address < map->info.start) return NULL;
    const uint64_t start = map->info.config_va;
    if (start && address >= start && address - start < PAGE) {
        const size_t delta = (size_t)(address - start);
        if (access != R || size > PAGE - delta) return NULL;
        return map->storage + map->config_offset + delta;
    }
    const uint64_t va = address - map->slide;
    size_t lo = 0, hi = map->meta.mapping_count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const mp_cachemeta_mapping *m = &map->meta.mappings[mid];
        if (va < m->address) {
            hi = mid;
        } else if (va - m->address >= m->size) {
            lo = mid + 1;
        } else {
            const uint64_t delta = va - m->address;
            if (size > m->size - delta || (m->init_prot & access) != access) return NULL;
            return map->storage + map->offsets[m->file_index] + (size_t)(m->file_offset + delta);
        }
    }
    return NULL;
}

int mp_cachemap_read(void *map, uint64_t address, uint8_t *bytes, size_t size) {
    const uint8_t *src = transfer(map, address, size, R);
    if (!bytes || !src) return 0;
    memcpy(bytes, src, size);
    return 1;
}

int mp_cachemap_write(void *map, uint64_t address, uint8_t *bytes, size_t size) {
    uint8_t *dst = transfer(map, address, size, RW);
    if (!bytes || !dst) return 0;
    memcpy(dst, bytes, size);
    return 1;
}

int mp_cachemap_fetch(void *context, uint64_t address, uint8_t *bytes, size_t size) {
    mp_cachemap *map = context;
    if (!map || !bytes || size != 4 || (address & 3)) return 0;
    const mp_cachemeta_handoff *h = &map->info.loader;
    if (address < h->text_va || address - h->text_va > h->text_size - 4) return 0;
    const uint8_t *src = transfer(map, address, size, RX);
    if (!src) return 0;
    memcpy(bytes, src, size);
    return 1;
}

mp_darwin_result mp_cachemap_query(const mp_cachemap *map, mp_cpu *cpu,
                                    mp_cpu_stop stop, mp_cpu_access fetch,
                                    mp_cpu_access copyout, void *context,
                                    mp_darwin_trap *trap) {
    if (!map || !copyout || !mp_darwin_decode(cpu, stop, fetch, context, trap))
        return MP_DARWIN_INVALID;
    const uint64_t dest = cpu->x[0];
    if (trap->raw_x16 != SHARED_REGION_CHECK || !dest || dest == UINT64_MAX)
        return MP_DARWIN_UNSUPPORTED;

    const uint64_t base = map->info.start;
    uint8_t result[8];
    for (unsigned i = 0; i < sizeof result; ++i) result[i] = (uint8_t)(base >> (8 * i));
    /* This profile only permits a separate private destination. */
    const int outside = dest < base ? base - dest >= sizeof result :
                                      dest - base >= map->info.size;
    const int ok = outside && dest <= UINT64_MAX - 7 &&
                   copyout(context, dest, result, sizeof result) == 1;
    cpu->x[0] = ok ? 0 : BAD_ADDRESS;
    cpu->x[1] = 0;
    cpu->nzcv = (cpu->nzcv & ~CARRY) | (ok ? 0 : CARRY);
    return MP_DARWIN_RESUME;
}
