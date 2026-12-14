#include "mp_cacherequest.h"

#include <string.h>

/* Byte-defined virtual ABI; no native structs or user pointers. */
enum {
    MAP_AND_SLIDE_2 = 536, FILE_BYTES = 12, MAP_BYTES = 48,
    MAP_LIMIT = MP_CACHEMETA_FILES * MP_CACHEMETA_MAPS_PER_FILE,
    BAD_ADDRESS = 14, BAD_FD = 9, NO_MEMORY = 12,
    MEMBER_ROW = 32, MAPPING_OFFSET = 16, MAPPING_COUNT = 20, MAX_SLIDE = 240
};
#define CARRY UINT32_C(0x20000000)

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t le64(const uint8_t *p) {
    return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static int separate(uint64_t a, uint64_t na, uint64_t b, uint64_t nb) {
    return a < b ? b - a >= na : a - b >= nb;
}

static int outside(const mp_cachemap_pin *p, uint64_t addr, uint64_t len, unsigned align) {
    return addr && !(addr % align) && len <= UINT64_MAX - addr &&
           separate(addr, len, p->start, p->size);
}

/* Cache metadata has been independently bounded. Each mapping must be the
 * exact unslid row, in file order, with no slide-info data or extensions.
 * Check max AND initial permissions, even for a read-only subrange of RW. */
static int matches(const mp_cachemeta_file *files, const mp_cachemap_pin *p,
                   const uint8_t *fds, const uint8_t *rows, size_t total) {
    mp_cachemeta_report report;
    if (mp_cachemeta_check(files, p->count, &p->cache, &report) != MP_CACHEMETA_OK ||
        report.mapping_count != total) return 0;
    const uint64_t max = le64(files[0].bytes + MAX_SLIDE);
    if (max > UINT32_MAX || (max ? p->bootstrap.slide >= max : p->bootstrap.slide != 0))
        return 0;
    size_t current = 0;
    for (size_t i = 0; i < p->count; ++i, fds += FILE_BYTES) {
        const uint8_t *src = files[i].bytes;
        const size_t offset = le32(src + MAPPING_OFFSET), count = le32(src + MAPPING_COUNT);
        if (le32(fds + 4) != count || le32(fds + 8) != (i ? 0 : max) ||
            count > total - current || offset > files[i].size ||
            count > (files[i].size - offset) / MEMBER_ROW) return 0;
        for (size_t j = 0; j < count; ++j, ++current, rows += MAP_BYTES) {
            const uint8_t *expected = src + offset + j * MEMBER_ROW;
            if (report.mappings[current].file_index != i || memcmp(rows, expected, 24) ||
                le64(rows + 24) || le64(rows + 32) || memcmp(rows + 40, expected + 24, 8))
                return 0;
        }
    }
    return current == total;
}

static mp_darwin_result reply(mp_cpu *c, uint32_t error) {
    c->x[0] = error;
    c->x[1] = 0;
    c->nzcv = (c->nzcv & ~CARRY) | (error ? CARRY : 0);
    return MP_DARWIN_RESUME;
}

mp_darwin_result mp_cacherequest_handle(mp_cachemap **map, const mp_cachemap_pin *pin,
                                         mp_bootsvc_t *services, const mp_darwinfiles *table,
                                         uint32_t owner, mp_cpu *cpu, mp_cpu_stop stop,
                                         mp_cpu_access fetch, mp_cpu_access read, void *context,
                                         mp_darwin_trap *trap) {
    if (!map || !pin || !pin->reference || !pin->count || pin->count > MP_CACHEMETA_FILES ||
        !pin->start || !pin->size || pin->size > UINT64_MAX - pin->start ||
        !services || !owner || !table || table->owner != owner || !read ||
        !mp_darwin_decode(cpu, stop, fetch, context, trap)) return MP_DARWIN_INVALID;
    const uint64_t nf = cpu->x[0], f = cpu->x[1], nm = cpu->x[2], m = cpu->x[3];
    const size_t extra = pin->config_reference.bytes || pin->config_reference.size;
    if (extra && (!pin->config_reference.bytes ||
                  pin->config_reference.size != MP_CACHEMAP_CONFIG_BYTES)) return MP_DARWIN_INVALID;
    if (*map || services->region_empty != 1 || trap->raw_x16 != MAP_AND_SLIDE_2 ||
        nf != pin->count + extra || nm < nf || nm > pin->count * MP_CACHEMETA_MAPS_PER_FILE + extra)
        return MP_DARWIN_UNSUPPORTED;
    const size_t nfbytes = (size_t)nf * FILE_BYTES, nmbytes = (size_t)nm * MAP_BYTES;
    if (!outside(pin, f, nfbytes, 4) || !outside(pin, m, nmbytes, 8) ||
        !separate(f, nfbytes, m, nmbytes)) return MP_DARWIN_UNSUPPORTED;

    /* One snapshot per complete array, before parsing either. */
    uint8_t fds[(MP_CACHEMETA_FILES + 1) * FILE_BYTES], rows[(MAP_LIMIT + 1) * MAP_BYTES];
    if (read(context, f, fds, nfbytes) != 1 || read(context, m, rows, nmbytes) != 1)
        return reply(cpu, BAD_ADDRESS);
    mp_cachemeta_file files[MP_CACHEMETA_FILES];
    for (size_t i = 0; i < pin->count; ++i) {
        const uint32_t fd = le32(fds + i * FILE_BYTES);
        /* Every file-backed row needs a live, task-owned virtual descriptor. */
        if (fd > INT32_MAX) return MP_DARWIN_UNSUPPORTED;
        mp_guestfs_file_t file;
        if (!mp_darwinfiles_view(table, owner, fd, &file)) return reply(cpu, BAD_FD);
        files[i] = (mp_cachemeta_file){file.bytes, file.length};
    }
    if (!matches(files, pin, fds, rows, (size_t)nm - extra)) return MP_DARWIN_UNSUPPORTED;
    mp_cachemap *pending = NULL;
    mp_cachemap_status status;
    if (!extra) {
        status = mp_cachemap_open(&pending, files, pin->count, pin);
    } else {
        /* The last row is not a file. Its offset is a private guest source
         * address. Copy once, without ever converting it to a host pointer. */
        const uint8_t *fd = fds + nfbytes - FILE_BYTES;
        const uint8_t *row = rows + nmbytes - MAP_BYTES;
        const uint64_t src = le64(row + 16), dst = le64(row);
        uint8_t page[MP_CACHEMAP_CONFIG_BYTES];
        if (le32(fd) != UINT32_MAX || le32(fd + 4) != 1 || le32(fd + 8) ||
            !dst || dst % sizeof page || le64(row + 8) != sizeof page ||
            le64(row + 24) || le64(row + 32) || le32(row + 40) != 1 || le32(row + 44) != 1 ||
            !outside(pin, src, sizeof page, sizeof page) ||
            !separate(src, sizeof page, f, nfbytes) || !separate(src, sizeof page, m, nmbytes))
            return MP_DARWIN_UNSUPPORTED;
        if (read(context, src, page, sizeof page) != 1) return reply(cpu, BAD_ADDRESS);
        status = mp_cachemap_open_configured(&pending, files, pin->count, pin, dst,
                                              (mp_cachemeta_file){page, sizeof page});
    }
    switch (status) {
    case MP_CACHEMAP_OK:
        if (!mp_bootsvc_set_empty_region(services, 0)) {
            mp_cachemap_close(&pending);
            return MP_DARWIN_UNSUPPORTED;
        }
        *map = pending;
        return reply(cpu, 0);
    case MP_CACHEMAP_ALLOCATION: return reply(cpu, NO_MEMORY);
    default: return MP_DARWIN_UNSUPPORTED;
    }
}
