#include "mp_cache_v5.h"

#include <stdlib.h>
#include <string.h>

enum {
    HEADER = 552, MAP = 32, PARALLEL = 56, CHILD = 56, PAGE = MP_CACHE_V5_PAGE,
    R = 1, RW = 3, RX = 5, AUTH = 1, CONST_DATA = 4, STUBS = 8, RO_DATA = 32,
    TPRO = 64, STARTS = 24
};
#define MAX_BYTES (UINT64_C(32) << 30)

static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t u64(const uint8_t *p) {
    return u32(p) | (uint64_t)u32(p + 4) << 32;
}
static int within(uint64_t cap, uint64_t start, uint64_t n) {
    return start <= cap && n <= cap - start;
}
static int get(const mp_cache_v5_source *s, size_t i, uint64_t at, uint8_t *p, size_t n) {
    return n && n <= 32 && within(s->sizes[i], at, n) &&
           s->read(s->context, i, at, p, n) == 1;
}
static int order(const void *a, const void *b) {
    const mp_cache_v5_row *x = a, *y = b;
    return (x->span.address > y->span.address) - (x->span.address < y->span.address);
}

/* Labels emitted by this builder profile only; they never set permissions. */
static int labels(const mp_cache_v5_row *row) {
    const uint64_t f = row->flags;
    const uint32_t init = row->span.init_prot;
    switch (row->max_prot) {
    case RX: return init == RX && (!f || f == STUBS);
    case R:  return init == R && (!f || f == RO_DATA);
    case RW: return (init == RW && (!f || f == AUTH)) ||
                    (init == R && (f == CONST_DATA || f == (CONST_DATA | AUTH)
                                                    || f == (CONST_DATA | TPRO)));
    default: return 0;
    }
}

/* The v5 table belongs to a data row but resides in the same member's
 * final read-only mapping. Its value_add is the MAIN base, even for a child.
 * Starts are byte offsets, not the subsequent chain's eight-byte strides. */
static mp_cache_v5_status starts(const mp_cache_v5_source *s, uint64_t base,
                                  mp_cache_v5_row *row) {
    uint8_t buf[32];
    const uint64_t at = row->slide_offset, count = row->span.size / PAGE;
    const size_t i = row->span.file_index;
    if (row->slide_size != STARTS + 2 * count) return MP_CACHE_V5_SLIDE;
    if (!get(s, i, at, buf, STARTS)) return MP_CACHE_V5_READ;
    if (u32(buf) != 5 || u32(buf + 4) != PAGE || u32(buf + 8) != count ||
        u64(buf + 16) != base) return MP_CACHE_V5_SLIDE;
    row->page_count = (uint32_t)count;
    for (uint64_t pos = STARTS; pos < row->slide_size; ) {
        const uint64_t remaining = row->slide_size - pos;
        const size_t n = remaining < sizeof buf ? (size_t)remaining : sizeof buf;
        if (!get(s, i, at + pos, buf, n)) return MP_CACHE_V5_READ;
        for (size_t j = 0; j < n; j += 2) {
            const unsigned delta = buf[j] | (unsigned)buf[j + 1] << 8;
            if (delta == 0xffff) continue;
            if ((delta & 7) || delta > PAGE - 8) return MP_CACHE_V5_SLIDE;
            ++row->pages_with_starts;
        }
        pos += n;
    }
    return MP_CACHE_V5_OK;
}

static mp_cache_v5_status member(const mp_cache_v5_source *s, size_t i,
                                  const mp_cachemeta_target *target,
                                  uint64_t *child_table, mp_cache_v5_report *r) {
    uint8_t buf[32], peer[32];
    const uint8_t nil[16] = {0};
    if (!get(s, i, 0, buf, 24)) return MP_CACHE_V5_READ;
    if (memcmp(buf, "dyld_v1  arm64e", 16) || u32(buf + 16) != HEADER)
        return MP_CACHE_V5_HEADER;
    const uint32_t maps = u32(buf + 20);
    if (!maps || maps > MP_CACHE_V5_MAPS_PER_FILE || maps > MP_CACHE_V5_ROWS - r->row_count)
        return MP_CACHE_V5_LIMIT;
    if (!get(s, i, 40, buf, 32)) return MP_CACHE_V5_READ;
    const uint64_t sig = u64(buf);
    /* Check the declared trailing range only. Never fetch its contents. */
    if (sig < PAGE || sig >= s->sizes[i] || u64(buf + 8) != s->sizes[i] - sig ||
        u64(buf + 16) || u64(buf + 24)) return MP_CACHE_V5_HEADER;

    if (!get(s, i, 88, buf, 24) || !get(s, i, 456, peer, 4)) return MP_CACHE_V5_READ;
    const uint32_t subtype = u32(peer);
    if (u64(buf + 16) != target->type || subtype > 1 ||
        (!i && subtype != target->subtype)) return MP_CACHE_V5_HEADER;
    if (!memcmp(buf, nil, 16)) return MP_CACHE_V5_MEMBER;
    for (size_t j = 0; j < i; ++j)
        if (!memcmp(r->uuids[j], buf, 16)) return MP_CACHE_V5_MEMBER;
    memcpy(r->uuids[i], buf, 16);
    uint64_t delta = 0;
    if (i) {
        /* Read the UUID and VM offset only; skip the 32-byte suffix. */
        if (!get(s, 0, *child_table + (i - 1) * CHILD, peer, 24)) return MP_CACHE_V5_READ;
        delta = u64(peer + 16);
        if (!delta || delta >= r->size || memcmp(peer, buf, 16)) return MP_CACHE_V5_MEMBER;
    } else if (memcmp(buf, target->uuid, 16)) return MP_CACHE_V5_MEMBER;

    if (!get(s, i, 216, buf, 32)) return MP_CACHE_V5_READ;
    if (u32(buf) != 1 || (u32(buf + 4) & (1u << 9))) return MP_CACHE_V5_HEADER;
    const uint64_t begin = u64(buf + 8), size = u64(buf + 16), limit = u64(buf + 24);
    if (!i) {
        if (!begin || !size || size > MAX_BYTES || (begin | size | limit) % PAGE ||
            !within(UINT64_MAX, begin, size) || limit > UINT64_MAX - (begin + size))
            return MP_CACHE_V5_RANGE;
        r->base = begin;
        r->size = size;
        r->max_slide = limit;
    } else if (begin != r->base + delta || size || limit) return MP_CACHE_V5_MEMBER;

    if (!get(s, i, 312, buf, 8) || !get(s, i, 392, peer, 8)) return MP_CACHE_V5_READ;
    const uint64_t parallel = u32(buf), child = u32(peer), children = u32(peer + 4);
    if (u32(buf + 4) != maps || parallel % 8 || parallel < HEADER + maps * MAP ||
        !within(PAGE, parallel, maps * PARALLEL)) return MP_CACHE_V5_TABLE;
    const uint64_t meta_end = parallel + maps * PARALLEL;
    if (children != (i ? 0 : s->count - 1) || (children && !child) ||
        (child && (child % 8 || child < meta_end))) return MP_CACHE_V5_TABLE;
    if (!i) *child_table = child;

    mp_cache_v5_row *rows = r->rows + r->row_count;
    uint64_t previous = begin, file_end = 0;
    for (uint32_t j = 0; j < maps; ++j) {
        mp_cache_v5_row *row = &rows[j];
        const uint64_t other = parallel + j * PARALLEL;
        if (!get(s, i, HEADER + j * MAP, buf, MAP) || !get(s, i, other, peer, 24))
            return MP_CACHE_V5_READ;
        if (memcmp(buf, peer, 24)) return MP_CACHE_V5_TABLE;
        if (!get(s, i, other + 24, peer, 32)) return MP_CACHE_V5_READ;
        if (memcmp(buf + 24, peer + 24, 8)) return MP_CACHE_V5_TABLE;
        const uint64_t addr = u64(buf), len = u64(buf + 8), offset = u64(buf + 16);
        if (!len || (addr | len) % PAGE || offset != file_end || !within(sig, offset, len) ||
            addr < previous || !within(r->size, addr - r->base, len)) return MP_CACHE_V5_RANGE;
        row->span = (mp_cachemeta_mapping){addr, len, offset, i, u32(buf + 28)};
        row->max_prot = u32(buf + 24);
        row->slide_offset = u64(peer);
        row->slide_size = u64(peer + 8);
        row->flags = u64(peer + 16);
        if (!labels(row) || (j && row->max_prot == RX)) return MP_CACHE_V5_LABEL;
        if (!j) {
            /* Universal data members are shared by both main variants.
             * Only stubs switch between development and production. */
            if (row->flags == STUBS) {
                if (!i || subtype != target->subtype) return MP_CACHE_V5_MEMBER;
            } else if (i && subtype != 1) return MP_CACHE_V5_MEMBER;
            if (addr != begin || (child && !within(len, child, children * CHILD)))
                return MP_CACHE_V5_TABLE;
            if (row->max_prot != RX && !(maps > 1 && row->max_prot == R))
                return MP_CACHE_V5_LABEL;
        }
        previous = addr + len;
        file_end += len;
    }

    const mp_cache_v5_row *last = &rows[maps - 1];
    if (maps > 1 && (last->max_prot != R || last->flags)) return MP_CACHE_V5_LABEL;
    for (uint32_t j = 0; j < maps; ++j) {
        const mp_cache_v5_row *row = &rows[j];
        const uint64_t at = row->slide_offset, n = row->slide_size;
        if (row->max_prot != RW) {
            if (at || n) return MP_CACHE_V5_SLIDE;
            continue;
        }
        /* SlideInfoChunk has no natural alignment guarantee. Distinguish
         * packed table locations from 8-byte-aligned fixups in the page. */
        if (!n || at < last->span.file_offset || !within(file_end, at, n))
            return MP_CACHE_V5_SLIDE;
        for (uint32_t k = 0; k < j; ++k) {
            if (rows[k].slide_size && at < rows[k].slide_offset + rows[k].slide_size &&
                rows[k].slide_offset < at + n) return MP_CACHE_V5_SLIDE;
        }
    }
    r->row_count += maps;
    return MP_CACHE_V5_OK;
}

static mp_cache_v5_status inspect(const mp_cache_v5_source *s,
                                  const mp_cachemeta_target *t, mp_cache_v5_report *r) {
    if (!s || !s->read || !s->sizes || !t || !s->count) return MP_CACHE_V5_ARGUMENT;
    if (s->count < 2 || s->count > MP_CACHE_V5_FILES) return MP_CACHE_V5_LIMIT;
    if (t->cpu != MP_CACHEMETA_ARM64E || t->type != 2 || t->subtype > 1)
        return MP_CACHE_V5_HEADER;
    uint64_t total = 0, children = 0;
    for (size_t i = 0; i < s->count; ++i) {
        if (!within(MAX_BYTES, total, s->sizes[i])) return MP_CACHE_V5_LIMIT;
        total += s->sizes[i];
        if (s->sizes[i] < PAGE) return MP_CACHE_V5_HEADER;
        mp_cache_v5_status status = member(s, i, t, &children, r);
        if (status) return status;
    }
    qsort(r->rows, r->row_count, sizeof r->rows[0], order);
    for (size_t i = 1; i < r->row_count; ++i) {
        const mp_cachemeta_mapping *prev = &r->rows[i - 1].span;
        if (r->rows[i].span.address < prev->address + prev->size) return MP_CACHE_V5_RANGE;
    }
    /* Validate all ranges BEFORE reading a single page start. The disjoint
     * region cap bounds the total start bytes to at most 4 MiB. */
    int saw_v5 = 0;
    for (size_t i = 0; i < r->row_count; ++i) {
        if (!r->rows[i].slide_size) continue;
        saw_v5 = 1;
        mp_cache_v5_status status = starts(s, r->base, &r->rows[i]);
        if (status) return status;
    }
    if (!saw_v5) return MP_CACHE_V5_SLIDE;
    r->file_count = s->count;
    return MP_CACHE_V5_OK;
}

mp_cache_v5_status mp_cache_v5_inspect(const mp_cache_v5_source *s,
                                       const mp_cachemeta_target *t, mp_cache_v5_report *out) {
    if (!out) return MP_CACHE_V5_ARGUMENT;
    memset(out, 0, sizeof *out);
    mp_cache_v5_status status = inspect(s, t, out);
    if (status) memset(out, 0, sizeof *out);
    return status;
}

int mp_cache_v5_locate(const mp_cache_v5_report *r, uint64_t slide, uint64_t address,
                       uint64_t n, size_t *file, uint64_t *offset) {
    if (!r || !file || !offset || !n || !r->file_count || r->file_count > MP_CACHE_V5_FILES ||
        r->row_count > MP_CACHE_V5_ROWS || slide % PAGE || slide > r->max_slide ||
        address < slide || address - slide < r->base ||
        !within(r->size, address - slide - r->base, n)) return 0;
    const uint64_t unslid = address - slide;
    size_t lo = 0, hi = r->row_count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const mp_cachemeta_mapping *m = &r->rows[mid].span;
        if (unslid < m->address) hi = mid;
        else if (unslid - m->address >= m->size) lo = mid + 1;
        else {
            const uint64_t delta = unslid - m->address;
            if (m->file_index >= r->file_count || !within(m->size, delta, n) ||
                !within(UINT64_MAX, m->file_offset, delta)) return 0;
            *file = m->file_index;
            *offset = m->file_offset + delta;
            return 1;
        }
    }
    return 0;
}
