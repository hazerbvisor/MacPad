#include "mp_bootloader_internal.h"

#include <string.h>

/* Only inventory declared structures. No file-backed code or pointer slot is
 * fetched. Mach-O and dyld_chained_* layout references are in README.md. */
enum { ARM64 = 0x0100000c, FAT_LIMIT = 32, CMD_LIMIT = 4096, SEC_LIMIT = 256 };
typedef struct {
    mp_bl_read read;
    void *user;
    uint64_t start, length;
    uint32_t remaining;
} reader;

typedef struct {
    uint64_t text_vm, text_size, text_file;
    int text, link, id, version, thread, uuid, code;
    int bad_commands7, bad_sections7;
    /* Five linkedit_data blobs, two SYMTAB arrays, six DYSYMTAB arrays. */
    struct { uint64_t off, bytes; } spans[13];
    unsigned used;
    uint64_t symbols, required_symbols;
} state;

static uint16_t u16(const uint8_t *p) {
    return (uint16_t)((unsigned)p[0] | (unsigned)p[1] << 8);
}

static uint32_t u32(const uint8_t *p) {
    return u16(p) | (uint32_t)u16(p + 2) << 16;
}

static uint32_t word(const uint8_t *p, int big) {
    if (!big) return u32(p);
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t wide(const uint8_t *p, int big) {
    return word(p + (big ? 4 : 0), big) | (uint64_t)word(p + (big ? 0 : 4), big) << 32;
}

static int inside(uint64_t base, uint64_t size, uint64_t at, uint64_t n) {
    return at >= base && at - base <= size && n <= size - (at - base);
}

static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a < b ? b - a < n : a - b < m);
}

static int get(reader *r, uint64_t at, uint8_t *p, size_t n) {
    if (!inside(0, r->length, at, n) || n > r->remaining) return 0;
    r->remaining -= (uint32_t)n;
    while (n) {
        const size_t part = n > 32 ? 32 : n;
        if (r->read(r->user, r->start + at, p, part) != 1) return 0;
        p += part;
        n -= part;
        at += part;
    }
    return 1;
}

static int named(const uint8_t *field, const char *literal) {
    char buf[16] = {0};
    memcpy(buf, literal, strlen(literal)); /* fixed literals, <= 16 bytes */
    return !memcmp(field, buf, 16);
}

/* The entry proof has a narrower policy than the format-12 census.
 * Check these records during the same bounded inventory, without a second
 * parser or any access to section contents. Cardinalities checked below. */
static int section7(const mp_bl_segment *seg, const uint8_t *name,
                    unsigned i, unsigned j, const uint8_t *q, uint64_t *end) {
    static const uint32_t attributes[7][5] = {
        {0x80000400u, 0, 2, 0, 0}, {0}, {0}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0}, {0}
    };
    const uint64_t addr = wide(q + 32, 0), n = wide(q + 40, 0);
    const uint32_t off = u32(q + 48), align = u32(q + 52);
    if (memcmp(q + 16, name, 16) || !n || addr < *end ||
        !inside(seg->vmaddr, seg->vmsize, addr, n) ||
        align > 31 || addr % (UINT64_C(1) << align) ||
        seg->attributes[j] != attributes[i][j] || u32(q + 56) || u32(q + 60) ||
        (attributes[i][j] == 1 ? off != 0 : off != addr) ||
        (!i && !j && !named(q, "__text"))) return 0;
    *end = addr + n;
    return 1;
}

static int segment(reader *r, mp_bl_slice *s, state *st, uint64_t at, uint32_t n) {
    uint8_t p[64] = {0};
    if (s->segment_count == MP_BL_MAX_SEGMENTS || n < 72 ||
        !get(r, at + 8, p, sizeof p)) return 0;
    const unsigned index = s->segment_count++;
    mp_bl_segment *m = &s->segments[index];
    m->vmaddr = wide(p + 16, 0);
    m->vmsize = wide(p + 24, 0);
    m->fileoff = wide(p + 32, 0);
    m->filesize = wide(p + 40, 0);
    m->maxprot = u32(p + 48);
    m->initprot = u32(p + 52);
    m->sections = u32(p + 56);
    m->flags = u32(p + 60);
    if (m->sections > SEC_LIMIT || n != 72 + 80 * m->sections ||
        m->vmsize > UINT64_MAX - m->vmaddr ||
        !inside(0, r->length, m->fileoff, m->filesize)) return 0;
    if (!m->vmsize || m->filesize > m->vmsize ||
        m->maxprot != m->initprot || (m->vmaddr | m->fileoff) % 4096 ||
        (m->initprot != 1 && m->initprot != 3 && m->initprot != 5))
        s->blockers |= MP_BL_LAYOUT;
    for (unsigned j = 0; j < index; j++) {
        const mp_bl_segment *a = &s->segments[j];
        if (overlap(a->vmaddr, a->vmsize, m->vmaddr, m->vmsize) ||
            overlap(a->fileoff, a->filesize, m->fileoff, m->filesize)) return 0;
    }
    static const char *const names[] = {
        "", "__TEXT", "__DATA_CONST", "__DATA", "__AUTH_CONST", "__AUTH",
        "__DATA_DIRTY", "__TPRO_CONST", "__LINKEDIT"
    };
    for (unsigned j = 1; j < sizeof names / sizeof *names; j++)
        if (named(p, names[j])) m->role = (uint16_t)j;
    const int text = m->role == MP_BL_TEXT;
    if (text) {
        if (st->text) return 0;
        st->text = 1;
        s->base = m->vmaddr;
        if (index || m->fileoff || m->filesize < s->header_size ||
            m->flags || m->initprot != 5 || m->sections != 1)
            s->blockers |= MP_BL_LAYOUT;
    } else if (named(p, "__LINKEDIT")) {
        if (st->link) return 0;
        st->link = (int)index + 1;
        if (m->sections || m->initprot != 1 || m->flags) s->blockers |= MP_BL_LAYOUT;
    } else if (m->initprot != 3 || m->sections != 1 ||
               !((index == 1 && named(p, "__DATA_CONST") && m->flags == 16) ||
                 (index == 2 && named(p, "__DATA") && !m->flags))) {
        s->blockers |= MP_BL_LAYOUT;
    }
    static const unsigned expected7[] = {5, 1, 2, 4, 4, 2, 0};
    if (index >= 7 || m->sections != expected7[index]) st->bad_sections7 = 1;
    const int detailed = s->raw_subtype == 0x80000002u && !st->bad_commands7 && !st->bad_sections7;
    uint64_t end = m->vmaddr, end7 = index ? m->vmaddr : s->header_size;
    for (unsigned j = 0; j < m->sections; j++) {
        uint8_t q[68];
        const uint64_t sec = at + 72 + 80 * j;
        if (detailed) {
            if (!get(r, sec, q, sizeof q)) return 0;
            m->attributes[j] = u32(q + 64);
            if (!section7(m, p, index, j, q, &end7)) st->bad_sections7 = 1;
        } else if (j < MP_BL_AUX_LIMIT) {
            if (!get(r, sec + 64, q + 64, 4)) return 0;
            m->attributes[j] = u32(q + 64);
        }
        if (s->raw_subtype == 0x80000002u && index >= 1 && index <= 4 && j < 4) {
            if (!detailed && !get(r, sec + 16, q + 16, 36)) return 0;
            if (memcmp(q + 16, p, 16)) s->arm64e_issues |= MP_BL12_LAYOUT;
            uint64_t addr = wide(q + 32, 0), bytes = wide(q + 40, 0);
            uint32_t off = u32(q + 48);
            if (addr < end || !inside(m->vmaddr, m->vmsize, addr, bytes)) {
                s->arm64e_issues |= MP_BL12_LAYOUT;
                continue;
            }
            end = addr + bytes;
            if (m->attributes[j] == 1 && !off) continue; /* S_ZEROFILL */
            if (m->attributes[j] || !inside(m->fileoff, m->filesize, off, bytes) ||
                off - m->fileoff != addr - m->vmaddr ||
                addr - m->vmaddr > UINT32_MAX || bytes > UINT32_MAX)
                s->arm64e_issues |= MP_BL12_LAYOUT;
            else {
                m->slot_begin[j] = (uint32_t)(addr - m->vmaddr);
                m->slot_size[j] = (uint32_t)bytes;
            }
        }
        if (!text) continue;
        if (!detailed && !get(r, sec, q, 32)) return 0;
        if (!named(q, "__text")) continue;
        if (st->code || !named(q + 16, "__TEXT") ||
            (!detailed && !get(r, sec + 32, q + 32, 20))) return 0;
        st->code = 1;
        st->text_vm = wide(q + 32, 0);
        st->text_size = wide(q + 40, 0);
        st->text_file = u32(q + 48);
        if (!inside(m->vmaddr, m->vmsize, st->text_vm, st->text_size) ||
            !inside(m->fileoff, m->filesize, st->text_file, st->text_size) ||
            st->text_file - m->fileoff != st->text_vm - m->vmaddr ||
            st->text_file < s->header_size ||
            (j >= MP_BL_AUX_LIMIT && !get(r, sec + 64, q + 64, 4))) return 0;
        if (m->initprot != 5 || m->maxprot != 5 || m->fileoff || q[64] ||
            (st->text_vm | st->text_file | st->text_size) % 4)
            st->text_size = 0;
    }
    return 1;
}

/* Read only the state descriptors and the PC from ARM_THREAD_STATE64. */
static int entry(reader *r, mp_bl_slice *s, uint64_t at, uint32_t n) {
    uint8_t p[8];
    const uint64_t end = at + n;
    at += 8;
    for (unsigned k = 0; k < 8 && at < end; k++) {
        if (end - at < 8 || !get(r, at, p, sizeof p)) return 0;
        const uint32_t flavor = u32(p), words = u32(p + 4);
        at += 8;
        if (!words || words > (end - at) / 4) return 0;
        if (flavor == 6) {
            if (words != 68 || s->has_entry || !get(r, at + 256, p, 8)) return 0;
            s->has_entry = 1;
            s->thread_state64_offset = at;
            s->pc = wide(p, 0);
        } else s->blockers |= MP_BL_ENTRY;
        at += 4 * (uint64_t)words;
    }
    return at == end;
}

static int data_slot(const mp_bl_segment *m, uint64_t rel) {
    for (unsigned j = 0; j < 4; ++j)
        if (inside(m->slot_begin[j], m->slot_size[j], rel, 8)) return 1;
    return 0;
}

/* Starts-table metadata only. No reads of slot contents here. */
static int starts(reader *r, mp_bl_slice *s, const state *st) {
    uint8_t p[28];
    const uint64_t at = s->fixups_offset, n = s->fixups_size;
    if (!st->link || n < 28) return 0;
    const mp_bl_segment *m = &s->segments[st->link - 1];
    if (m->initprot != 1 || m->maxprot != 1 || at < s->header_size ||
        !inside(m->fileoff, m->filesize, at, n) || !get(r, at, p, sizeof p)) return 0;
    if (u32(p)) {
        s->blockers |= MP_BL_CHAINS;
        s->arm64e_issues |= MP_BL12_TABLE;
        return 1;
    }
    const uint32_t first = u32(p + 4), imp = u32(p + 8), sym = u32(p + 12);
    s->imports = u32(p + 16);
    if (s->imports || u32(p + 20) != 1 || u32(p + 24)) s->blockers |= MP_BL_CHAINS;
    if (first % 4 || (imp && imp < first) || (sym && sym < imp) ||
        s->imports || u32(p + 20) > 3 || u32(p + 24))
        s->arm64e_issues |= MP_BL12_TABLE;
    if (first < 28 || !inside(0, n, first, 4) || imp > n || sym > n ||
        !get(r, at + first, p, 4)) return 0;
    const uint32_t count = u32(p);
    const uint64_t room = imp ? imp : (sym ? sym : n);
    if (!count || count > s->segment_count || !inside(0, room, first, 4 + 4 * count))
        return 0;
    if (count != s->segment_count) {
        s->blockers |= MP_BL_CHAINS;
        s->arm64e_issues |= MP_BL12_TABLE;
    }
    uint32_t seen[MP_BL_MAX_SEGMENTS] = {0}, lengths[MP_BL_MAX_SEGMENTS] = {0};
    unsigned populated = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!get(r, at + first + 4 + 4 * i, p, 4)) return 0;
        const uint32_t off = u32(p);
        if (!off) continue;
        if (off < 4 + 4 * count || !inside(first, room - first, (uint64_t)first + off, 22) ||
            !get(r, at + first + off, p, 22)) return 0;
        const uint32_t size = u32(p);
        mp_bl_segment *seg = &s->segments[i];
        seg->page_size = u16(p + 4);
        seg->pointer_format = u16(p + 6);
        seg->page_count = u16(p + 20);
        if (size < 22u + 2u * seg->page_count || size > room - first - off) return 0;
        for (unsigned j = 0; j < i; j++)
            if (overlap(seen[j], lengths[j], off, size)) return 0;
        if (off % 4 || size % 2 || u32(p + 16) || seg->vmaddr < s->base ||
            wide(p + 8, 0) != seg->vmaddr - s->base) s->arm64e_issues |= MP_BL12_TABLE;
        if (seg->pointer_format != 12 || seg->page_size != 16384 ||
            !seg->page_count || seg->page_count > MP_BL_AUX_LIMIT ||
            seg->initprot != 3 || seg->maxprot != 3 || (seg->flags & ~16u) ||
            (uint64_t)seg->page_size * seg->page_count > seg->vmsize)
            s->arm64e_issues |= MP_BL12_FORMAT;
        for (unsigned j = 0; j < seg->page_count && j < MP_BL_AUX_LIMIT; j++) {
            uint8_t b[2];
            if (!get(r, at + first + off + 22 + 2 * j, b, 2)) return 0;
            const unsigned pos = u16(b);
            seg->page_start[j] = (uint16_t)pos;
            if (pos == 0xffff) continue;
            if (pos % 8 || pos + 8 > seg->page_size ||
                !data_slot(seg, (uint64_t)j * seg->page_size + pos) ||
                !inside(0, seg->filesize, (uint64_t)j * seg->page_size + pos, 8))
                s->arm64e_issues |= MP_BL12_PAGE;
            else s->arm64e_starts++;
        }
        seen[i] = off;
        lengths[i] = size;
        populated++;
        if ((seg->page_size != 4096 && seg->page_size != 16384) ||
            (seg->pointer_format != 2 && seg->pointer_format != 6) ||
            !seg->page_count || seg->vmaddr < s->base || seg->vmaddr - s->base != wide(p + 8, 0) ||
            u32(p + 16) || seg->initprot != 3 ||
            (uint64_t)(seg->page_count - 1) * seg->page_size >= seg->vmsize)
            s->blockers |= MP_BL_CHAINS;
    }
    if (!populated) s->blockers |= MP_BL_CHAINS;
    return 1;
}

/* Compatibility with the observed seven-segment standalone layout. Only
 * enable the read-only local slot census, never mapping or execution. */
static void shape(mp_bl_slice *s) {
    static const uint16_t roles[] = { MP_BL_TEXT, MP_BL_CONST, MP_BL_AUTH_CONST,
        MP_BL_DATA, MP_BL_DIRTY, MP_BL_TPRO, MP_BL_LINKEDIT };
    static const unsigned pages[] = {0, 1, 2, 1, 1, 0, 0};
    uint64_t cursor = s->base;
    if (s->raw_subtype != 0x80000002u || s->flags != 0x85u || s->slice_size > 4194304 ||
        s->blockers & (MP_BL_ROLE | MP_BL_ENTRY | MP_BL_IDENTITY | MP_BL_PLATFORM | MP_BL_SUBTYPE))
        s->arm64e_issues |= MP_BL12_HEADER;
    if (!s->has_fixups || !s->arm64e_starts) s->arm64e_issues |= MP_BL12_TABLE;
    if (s->segment_count != 7) s->arm64e_issues |= MP_BL12_LAYOUT;
    for (unsigned i = 0; i < s->segment_count && i < 7; i++) {
        const mp_bl_segment *m = &s->segments[i];
        unsigned expected = !i ? 5 : i == 6 ? 1 : 3;
        unsigned flags = i == 1 ? 16 : i == 5 ? 4 : 0;
        if (m->role != roles[i] || m->initprot != expected || m->maxprot != expected ||
            m->flags != flags || m->vmaddr != cursor || !m->vmsize || !m->filesize ||
            (m->vmaddr | m->vmsize | m->fileoff) % 16384 || m->vmaddr < s->base ||
            m->fileoff != m->vmaddr - s->base || m->filesize > m->vmsize ||
            (i < 6 && m->filesize != m->vmsize) ||
            (i == 6 && (m->sections || m->fileoff + m->filesize != s->slice_size)) ||
            (i < 6 && (!m->sections || m->sections > (i ? 4u : 5u))))
            s->arm64e_issues |= MP_BL12_LAYOUT;
        if (m->page_count != pages[i] || (pages[i] && m->pointer_format != 12))
            s->arm64e_issues |= MP_BL12_FORMAT;
        cursor = m->vmaddr + m->vmsize;
    }
    if (s->arm64e_issues) s->arm64e_starts = 0;
}

/* Only familiar extra command envelopes, never their payloads. A command
 * match does not validate code signatures, bindings or symbol tables. */
static int envelope(const mp_bl_slice *s, uint32_t cmd, uint32_t n) {
    if (s->extra_commands >= MP_BL_AUX_LIMIT) return 0;
    for (unsigned j = 0; j < s->extra_commands; j++)
        if (s->extra_ids[j] == cmd) return 0;
    switch (cmd) {
    case 2: return n == 24; /* LC_SYMTAB */
    case 0xb: return n == 80; /* LC_DYSYMTAB */
    case 0x80000033u: case 0x2a: case 0x1e: case 0x26: case 0x29: case 0x1d:
        return n == 16;
    default: return 0;
    }
}

/* Read only fields inside a recognized load command. Neither offsets nor
 * counts cause any payload reads, even for a code signature or export trie. */
static int collect_spans(reader *r, state *st, uint32_t cmd, uint64_t at) {
    const unsigned sym[] = {16, 1}; /* nlist_64, string bytes */
    const unsigned dyn[] = {8, 56, 4, 4, 8, 8}; /* see dysymtab_command */
    const unsigned blob[] = {1};
    const unsigned *width = cmd == 2 ? sym : cmd == 0xb ? dyn : blob;
    const unsigned count = cmd == 2 ? 2 : cmd == 0xb ? 6 : 1;
    uint8_t pair[8];
    if (cmd == 0x2a) return 1; /* LC_SOURCE_VERSION has no offsets */
    if (cmd == 0xb) {
        /* Local, external and undefined groups index LC_SYMTAB. That
         * command may occur later; check the highest exclusive end then. */
        for (unsigned i = 0; i < 3; ++i, at += 8) {
            if (!get(r, at, pair, sizeof pair)) return 0;
            uint64_t end = (uint64_t)u32(pair) + u32(pair + 4);
            if (u32(pair + 4) && end > st->required_symbols) st->required_symbols = end;
        }
    }
    for (unsigned i = 0; i < count; ++i, at += 8) {
        if (st->used >= sizeof st->spans / sizeof st->spans[0] ||
            !get(r, at, pair, sizeof pair)) return 0;
        uint32_t entries = u32(pair + 4);
        if (cmd == 2 && !i) st->symbols = entries;
        st->spans[st->used].off = u32(pair);
        st->spans[st->used++].bytes = (uint64_t)entries * width[i];
    }
    return 1;
}

static int spans_valid(const mp_bl_slice *s, const state *st) {
    if (!st->used) return 1;
    if (!st->link || st->required_symbols > st->symbols) return 0;
    const mp_bl_segment *link = &s->segments[st->link - 1];
    for (unsigned i = 0; i < st->used; ++i) {
        const uint64_t at = st->spans[i].off, n = st->spans[i].bytes;
        if (!n && !at) continue;
        if (!inside(link->fileoff, link->filesize, at, n) ||
            overlap(s->fixups_offset, s->fixups_size, at, n)) return 0;
        for (unsigned j = 0; j < i; ++j)
            if (overlap(st->spans[j].off, st->spans[j].bytes, at, n)) return 0;
    }
    return 1;
}

/* Only the structural subset of entryproof7. No external identity, guest
 * reservations, pointer words or instructions are available to this check. */
static uint32_t entry7(const mp_bl_slice *s, const state *st) {
    static const uint32_t aux[] = {0x80000033u, 2, 0xb, 0x2a, 0x1e, 0x26, 0x29, 0x1d};
    const uint32_t blockers = MP_BL_UNPINNED | MP_BL_ARM64E | MP_BL_LAYOUT |
        MP_BL_COMMANDS | MP_BL_CHAINS | MP_BL_FLAGS | (s->slice_offset ? MP_BL_FAT : 0);
    if (s->raw_subtype != 0x80000002u) return MP_BL7_UNCHECKED;
    if (s->arm64e_issues || s->arm64e_starts != 5 || s->segment_count != 7)
        return MP_BL7_FORMAT;
    const mp_bl_segment *link = &s->segments[6]; /* checked endpoints */
    if (s->flags != 0x85 || s->filetype != 7 || s->platform != 1 ||
        !s->minos || s->sdk < s->minos || !s->has_uuid || !s->has_entry ||
        !s->entry_in_text || s->base || s->pc != s->entry_offset ||
        link->vmaddr + link->vmsize > MP_BL7_MAX_BYTES) return MP_BL7_HEADER;
    if (s->blockers != blockers || st->bad_commands7 || s->extra_commands != 8 ||
        memcmp(s->extra_ids, aux, sizeof aux) || !s->has_fixups ||
        s->imports || s->fixups_size != 176) return MP_BL7_COMMANDS;
    return st->bad_sections7 ? MP_BL7_SECTIONS : MP_BL7_METADATA_ONLY;
}

static int inventory(reader *r, mp_bl_slice *s, int fat, uint32_t outer) {
    uint8_t p[32];
    state st = {0};
    if (!get(r, 0, p, 32) || u32(p) != 0xfeedfacfu || u32(p + 4) != ARM64) return 0;
    s->slice_offset = r->start;
    s->slice_size = r->length;
    s->raw_subtype = u32(p + 8);
    s->filetype = u32(p + 12);
    const uint32_t count = u32(p + 16), length = u32(p + 20);
    s->header_size = 32 + (uint64_t)length;
    st.bad_commands7 = count != 20 || s->header_size != 2568;
    s->flags = u32(p + 24);
    s->blockers = MP_BL_UNPINNED;
    if (fat) {
        if ((outer ^ s->raw_subtype) & 0xffffffu) return 0;
        s->blockers |= MP_BL_FAT;
        if (outer != s->raw_subtype) s->blockers |= MP_BL_SUBTYPE;
    }
    if (s->raw_subtype)
        s->blockers |= (s->raw_subtype & 0xffffffu) == 2 ? MP_BL_ARM64E : MP_BL_SUBTYPE;
    if (s->filetype != 7) s->blockers |= MP_BL_ROLE;
    if (s->flags != 1 || u32(p + 28)) s->blockers |= MP_BL_FLAGS;
    if (u32(p + 28)) s->arm64e_issues |= MP_BL12_HEADER;
    if (!count || count > CMD_LIMIT || length < count * 8 || length > 1024 * 1024 ||
        s->header_size > r->length) return 0;
    uint64_t at = 32;
    for (unsigned i = 0; i < count; i++) {
        if (s->header_size - at < 8 || !get(r, at, p, 8)) return 0;
        const uint32_t cmd = u32(p), n = u32(p + 4);
        if (n < 8 || n % 8 || n > s->header_size - at) return 0;
        if ((cmd == 5 && n != 288) || (cmd == 15 && n != 32) ||
            (cmd == 0x32 && n != 32)) st.bad_commands7 = 1;
        switch (cmd) {
        case 0x19:
            if (!segment(r, s, &st, at, n)) return 0;
            break;
        case 0x1b: {
            const uint8_t zero[16] = {0};
            if (st.uuid++ || n != 24 || !get(r, at + 8, s->uuid, 16)) return 0;
            s->has_uuid = memcmp(s->uuid, zero, 16) != 0;
            break;
        }
        case 0x0f: {
            static const char id[] = "/usr/lib/dyld";
            if (st.id++ || n < 16 || !get(r, at + 8, p, 4)) return 0;
            uint32_t off = u32(p);
            if (off < 12 || off >= n) return 0;
            if (off != 12 || n - off < sizeof id) s->blockers |= MP_BL_IDENTITY;
            else if (!get(r, at + off, p, sizeof id)) return 0;
            else if (memcmp(id, p, sizeof id))
                s->blockers |= MP_BL_IDENTITY;
            break;
        }
        case 0x32:
            if (n < 24 || !get(r, at + 8, p, 16) || u32(p + 12) != (n - 24) / 8) return 0;
            if (!st.version || u32(p) == 1) {
                s->platform = u32(p);
                s->minos = u32(p + 4);
                s->sdk = u32(p + 8);
            }
            if (st.version++) s->blockers |= MP_BL_PLATFORM;
            break;
        case 5:
            if (st.thread++ || !entry(r, s, at, n)) return 0;
            break;
        case 0x80000034u:
            if (s->has_fixups || n != 16 || !get(r, at + 8, p, 8)) return 0;
            s->has_fixups = 1;
            s->fixups_offset = u32(p);
            s->fixups_size = u32(p + 4);
            break;
        default:
            if (!envelope(s, cmd, n)) s->arm64e_issues |= MP_BL12_COMMAND;
            else if (s->raw_subtype == 0x80000002u && s->filetype == 7) {
                if (!collect_spans(r, &st, cmd, at + 8)) return 0;
                if (cmd == 0x29 && st.spans[st.used - 1].bytes % 8)
                    s->arm64e_issues |= MP_BL12_COMMAND; /* data_in_code_entry */
            }
            if (s->extra_commands < MP_BL_AUX_LIMIT) s->extra_ids[s->extra_commands] = cmd;
            s->extra_commands++;
            s->blockers |= MP_BL_COMMANDS;
        }
        at += n;
    }
    if (at != s->header_size) return 0;
    if (!s->has_uuid || !st.id) s->blockers |= MP_BL_IDENTITY;
    if (s->platform != 1 || !s->minos) s->blockers |= MP_BL_PLATFORM;
    if (!st.text || !st.link || st.link != (int)s->segment_count ||
        s->segment_count != 4 || count > 128 || r->length > 4194304) s->blockers |= MP_BL_LAYOUT;
    if (s->has_entry && s->pc && !(s->pc % 4) &&
        inside(st.text_vm, st.text_size, s->pc, 4)) {
        s->entry_in_text = 1;
        s->entry_offset = st.text_file + (s->pc - st.text_vm);
        s->text_offset = st.text_file;
        s->text_size = st.text_size;
    } else s->blockers |= MP_BL_ENTRY;
    if (!spans_valid(s, &st)) s->arm64e_issues |= MP_BL12_COMMAND;
    /* Don't read a starts table that shares bytes with a declared blob. */
    if (!s->has_fixups || (s->raw_subtype == 0x80000002u &&
                           (s->arm64e_issues & MP_BL12_COMMAND)))
        s->blockers |= MP_BL_CHAINS;
    else if (!starts(r, s, &st)) return 0;
    shape(s);
    s->entry7_status = entry7(s, &st);
    return 1;
}

static int scan(reader *r, mp_bl_report *out) {
    uint8_t p[32];
    if (!get(r, 0, p, 8)) return 0;
    const uint32_t magic = u32(p);
    if (magic == 0xfeedfacfu) {
        out->count = 1;
        return inventory(r, &out->slices[0], 0, 0);
    }
    const int big = magic == 0xbebafecau || magic == 0xbfbafecau;
    if (!big && magic != 0xcafebabeu && magic != 0xcafebabfu) return 0;
    const int fat64 = magic == 0xbfbafecau || magic == 0xcafebabfu;
    const uint32_t count = word(p + 4, big), width = fat64 ? 32 : 20;
    if (!count || count > FAT_LIMIT || 8 + width * count > r->length) return 0;
    uint64_t off[FAT_LIMIT], size[FAT_LIMIT];
    uint32_t cpu[FAT_LIMIT], raw[FAT_LIMIT];
    for (unsigned i = 0; i < count; i++) {
        if (!get(r, 8 + i * width, p, width)) return 0;
        cpu[i] = word(p, big);
        raw[i] = word(p + 4, big);
        off[i] = fat64 ? wide(p + 8, big) : word(p + 8, big);
        size[i] = fat64 ? wide(p + 16, big) : word(p + 12, big);
        uint32_t align = word(p + (fat64 ? 24 : 16), big);
        if (align > 31 || (fat64 && word(p + 28, big)) ||
            off[i] % (UINT64_C(1) << align) || off[i] < 8 + width * count ||
            !size[i] || !inside(0, r->length, off[i], size[i])) return 0;
        for (unsigned j = 0; j < i; j++)
            if (overlap(off[j], size[j], off[i], size[i])) return 0;
    }
    for (unsigned i = 0; i < count; i++) {
        if (cpu[i] != ARM64) continue;
        if (out->count == MP_BL_MAX_SLICES) return 0;
        r->start = off[i];
        r->length = size[i];
        if (!inventory(r, &out->slices[out->count++], 1, raw[i])) return 0;
    }
    return out->count != 0;
}

int mp_bootloader_profile(mp_bl_read read_bytes, void *user, uint64_t size, mp_bl_report *out) {
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    reader r = {read_bytes, user, 0, size, MP_BL_READ_LIMIT};
    if (!read_bytes || !scan(&r, out)) {
        memset(out, 0, sizeof *out);
        return 0;
    }
    for (unsigned i = 0; i < out->count; ++i) {
        mp_bl_slice *s = &out->slices[i];
        if (s->raw_subtype == 0x80000002u && (out->count != 1 ||
            size > MP_BL7_MAX_BYTES || s->slice_offset % 16384))
            s->entry7_status = MP_BL7_WRAPPER;
    }
    out->bytes_read = MP_BL_READ_LIMIT - r.remaining;
    return 1;
}

const mp_bl_slice *mp_bootloader_slice(const mp_bl_report *report, unsigned index) {
    if (!report || index >= MP_BL_MAX_SLICES || index >= report->count) return NULL;
    return &report->slices[index];
}

const mp_bl_segment *mp_bootloader_segment(const mp_bl_slice *slice, unsigned index) {
    if (!slice || index >= MP_BL_MAX_SEGMENTS || index >= slice->segment_count) return NULL;
    return &slice->segments[index];
}

/* Explicit local-only inspection of an existing immutable caller buffer.
 * The hosted metadata reader is independent and never calls this function.
 * USERLAND24: next is eleven bits in units of eight bytes. For authenticated
 * rebases the low 32 bits are a guest image offset, NOT an authenticated VA.
 * Preserve the distinction; never convert auth slots to ordinary pointers. */
typedef struct { const uint8_t *data; size_t length; } buffer;

static int buffer_read(void *user, uint64_t offset, void *dst, size_t n) {
    const buffer *file = user;
    if (offset > file->length || n > file->length - offset) return 0;
    memcpy(dst, file->data + (size_t)offset, n);
    return 1;
}

static int target_mapped(const mp_bl_slice *s, uint64_t offset) {
    for (unsigned j = 0; j + 1 < s->segment_count; ++j) {
        const mp_bl_segment *seg = &s->segments[j];
        if (!(seg->flags & 4u) &&
            inside(seg->vmaddr - s->base, seg->vmsize, offset, 1)) return 1;
    }
    return 0;
}

int mp_bl_count_arm64e_if(const uint8_t *file, size_t length, mp_bl_chain_counts *out,
                          mp_bl_profile_filter filter, void *context) {
    mp_bl_report report;
    mp_bl_chain_counts counts = {0};
    if (!out) return 0;
    *out = counts;
    buffer snapshot = {file, length};
    if (!file || !mp_bootloader_profile(buffer_read, &snapshot, length, &report) ||
        report.count != 1) return 0;
    const mp_bl_slice *s = &report.slices[0];
    if (s->arm64e_issues || !s->arm64e_starts) return 0;
    if (filter && filter(s, file, context) != 1) return 0;
    for (unsigned i = 1; i < 5; ++i) {
        const mp_bl_segment *seg = &s->segments[i];
        for (unsigned p = 0; p < seg->page_count; ++p) {
            uint32_t pos = seg->page_start[p];
            if (pos == 0xffff) continue;
            counts.pages++;
            for (;;) {
                uint64_t rel = (uint64_t)p * seg->page_size + pos;
                if (pos + 8 > seg->page_size || !inside(0, seg->filesize, rel, 8) ||
                    !data_slot(seg, rel)) return 0;
                /* The span and its enclosing slice were checked by scan(). */
                uint64_t slot = s->slice_offset + seg->fileoff + rel;
                if (!inside(0, length, slot, 8)) return 0;
                const uint64_t raw = wide(file + (size_t)slot, 0);
                const unsigned next = (unsigned)(raw >> 51) & 0x7ffu;
                if ((raw >> 62) & 1) return 0; /* no imports, no binds */
                if (raw >> 63) {
                    if (!target_mapped(s, (uint32_t)raw)) return 0;
                    counts.authenticated++;
                } else {
                    if (!target_mapped(s, raw & UINT64_C(0x7ffffffffff))) return 0;
                    counts.plain++;
                    if ((raw >> 43) & 255) counts.tagged++;
                }
                if (!next) break;
                pos += 8 * next; /* strictly monotonic and bounded by this page */
            }
        }
    }
    if (counts.pages != s->arm64e_starts) return 0;
    *out = counts;
    return 1;
}

int mp_bootloader_count_arm64e(const uint8_t *file, size_t length, mp_bl_chain_counts *out) {
    return mp_bl_count_arm64e_if(file, length, out, NULL, NULL);
}
