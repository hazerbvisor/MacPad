#include "mp_link.h"

#include <stdio.h>
#include <string.h>

/* Classic and chained fixture subsets for one small direct dependency.
 * These bounds are independent of the guest's metadata. */
enum { MAX_STREAM = 65536, MAX_FIXUPS = 128, MAX_NAME = 255 };
typedef struct { const uint8_t *p; size_t left; } cursor;

static int stream(const mp_image *image, mp_image_span span, cursor *c) {
    if (!image->file || span.size > MAX_STREAM || span.offset > image->size ||
        span.size > image->size - span.offset)
        return 0;
    *c = (cursor){image->file + span.offset, span.size};
    return 1;
}

static uint8_t take(cursor *c) {
    --c->left;
    return *c->p++;
}

static int uleb(cursor *c, uint64_t *out) {
    uint64_t v = 0;
    for (unsigned shift = 0; shift < 64 && c->left; shift += 7) {
        uint8_t b = take(c);
        if (shift == 63 && b > 1) return 0;
        v |= (uint64_t)(b & 127u) << shift;
        if (!(b & 128u)) {
            *out = v;
            return 1;
        }
    }
    return 0;
}

/* A nonempty bounded string from the borrowed file, including its terminator. */
static const char *name(cursor *c) {
    size_t n = c->left < MAX_NAME + 1 ? c->left : MAX_NAME + 1;
    const uint8_t *end = memchr(c->p, 0, n);
    if (!end || end == c->p) return NULL;
    const char *result = (const char *)c->p;
    c->left -= (size_t)(end - c->p) + 1;
    c->p = end + 1;
    return result;
}

static int mapped(const mp_image *image, uint64_t address) {
    for (size_t i = 0; i < image->segment_count; ++i) {
        const mp_image_segment *s = &image->segments[i];
        if (s->bytes && (s->initprot & MP_IMAGE_R) && address >= s->vmaddr &&
            address - s->vmaddr < s->vmsize)
            return 1;
    }
    return 0;
}

int mp_link_export(const mp_image *image, const char *symbol, uint64_t *address) {
    cursor trie;
    if (!image || !symbol || !*symbol || !address ||
        image->segment_count > MP_IMAGE_SEGMENTS || strlen(symbol) > MAX_NAME ||
        !stream(image, image->exports, &trie))
        return 0;

    /* Only traverse edges of the requested symbol. Each edge consumes at
     * least one character; child offsets must advance beyond the parent. */
    size_t pos = 0;
    while (pos < trie.left) {
        cursor node = {trie.p + pos, trie.left - pos};
        uint64_t terminal;
        if (!uleb(&node, &terminal) || terminal >= node.left) return 0;
        cursor value = {node.p, (size_t)terminal};
        node.p += terminal;
        node.left -= terminal;
        unsigned children = take(&node);
        uint64_t match = 0, first = trie.left;
        size_t consumed = 0;
        for (unsigned i = 0; i < children; ++i) {
            const char *edge = name(&node);
            uint64_t offset;
            if (!edge || !uleb(&node, &offset) || offset <= pos || offset >= trie.left)
                return 0;
            if (offset < first) first = offset;
            size_t length = strlen(edge);
            if (!strncmp(symbol, edge, length)) {
                if (match) return 0;
                match = offset;
                consumed = length;
            }
        }
        if (first < trie.left - node.left) return 0;
        if (!*symbol) {
            uint64_t flags, delta;
            if (!uleb(&value, &flags) || flags != 0 || !uleb(&value, &delta) ||
                value.left || delta > UINT64_MAX - image->base ||
                !mapped(image, image->base + delta))
                return 0;
            *address = image->base + delta;
            return 1;
        }
        if (!match) return 0;
        symbol += consumed;
        pos = (size_t)match;
    }
    return 0;
}

typedef struct { uint8_t *slot; uint64_t value; } fixup;
typedef struct { fixup items[MAX_FIXUPS]; size_t count; } plan;

static int append(plan *p, const mp_image *image, const mp_image_segment *segment,
                  uint64_t offset, int bind, uint64_t target) {
    if (p->count >= MAX_FIXUPS || !segment || !segment->bytes ||
        segment->initprot != (MP_IMAGE_R | MP_IMAGE_W) ||
        offset > segment->vmsize || segment->vmsize - offset < 8 ||
        offset > SIZE_MAX - 7 || (offset & 7u))
        return 0;
    uint8_t *slot = segment->bytes + (size_t)offset;
    for (size_t i = 0; i < p->count; ++i)
        if (p->items[i].slot == slot) return 0;
    if (!bind) {
        uint64_t raw = 0;
        for (unsigned i = 0; i < 8; ++i) raw |= (uint64_t)slot[i] << (8 * i);
        if (raw > UINT64_MAX - image->slide) return 0;
        target = raw + image->slide;
        if (!mapped(image, target)) return 0;
    }
    p->items[p->count++] = (fixup){slot, target};
    return 1;
}

/* Pointer rebases and eager ordinal-one binds. Unsupported encodings,
 * nonzero addends, weak/lazy imports and missing DONE are errors. */
static int decode(plan *p, const mp_image *image, const mp_image *dependency) {
    const int bind = dependency != NULL;
    cursor c;
    if (!stream(image, bind ? image->bind : image->rebase, &c)) return 0;
    if (!c.left) return 1;
    const mp_image_segment *segment = NULL;
    const char *symbol = NULL;
    uint64_t offset = 0, target = 0;
    int type_ok = 0, ordinal_ok = 0;
    while (c.left) {
        uint8_t byte = take(&c);
        unsigned op = byte & 0xf0u, imm = byte & 15u;
        uint64_t count = 1, skip = 0;
        if (!byte) {
            while (c.left) if (take(&c)) return 0;
            return 1;
        }
        if (op == (bind ? 0x50u : 0x10u)) {
            if (imm != 1) return 0;
            type_ok = 1;
            continue;
        }
        if (op == (bind ? 0x70u : 0x20u)) {
            if (imm >= image->segment_count || !uleb(&c, &offset)) return 0;
            segment = &image->segments[imm];
            if (offset > segment->vmsize) return 0;
            continue;
        }
        if (byte == (bind ? 0x80u : 0x30u) || (!bind && op == 0x40u)) {
            uint64_t delta = imm * 8u;
            if (op != 0x40u && !uleb(&c, &delta)) return 0;
            if (!segment || delta > UINT64_MAX - offset ||
                offset + delta > segment->vmsize)
                return 0;
            offset += delta;
            continue;
        }
        if (bind) {
            if (byte == 0x11) { ordinal_ok = 1; continue; }
            if (byte == 0x20) {
                uint64_t ordinal;
                if (!uleb(&c, &ordinal) || ordinal != 1) return 0;
                ordinal_ok = 1;
                continue;
            }
            if (byte == 0x40) {
                symbol = name(&c);
                if (!symbol || !mp_link_export(dependency, symbol, &target)) return 0;
                continue;
            }
            if (byte == 0x60) {
                if (!c.left || take(&c) != 0) return 0;
                continue;
            }
            if (!symbol || !ordinal_ok) return 0;
            if (op == 0xb0) skip = imm * 8u;
            else if (byte == 0xa0) { if (!uleb(&c, &skip)) return 0; }
            else if (byte == 0xc0) {
                if (!uleb(&c, &count) || !uleb(&c, &skip)) return 0;
            } else if (byte != 0x90) return 0;
        } else {
            if (op == 0x50) count = imm;
            else if (byte == 0x60) { if (!uleb(&c, &count)) return 0; }
            else if (byte == 0x70) { if (!uleb(&c, &skip)) return 0; }
            else if (byte == 0x80) {
                if (!uleb(&c, &count) || !uleb(&c, &skip)) return 0;
            } else return 0;
        }
        if (!type_ok || !count || count > MAX_FIXUPS - p->count) return 0;
        for (uint64_t i = 0; i < count; ++i) {
            if (!append(p, image, segment, offset, bind, target) ||
                offset > UINT64_MAX - 8 || skip > UINT64_MAX - 8 - offset)
                return 0;
            offset += 8 + skip;
        }
    }
    return 0;
}

/* Modern, non-authenticated ARM64 subset. The encoder layout follows LLVM
 * lld/MachO/SyntheticSections.cpp: aligned starts, ordered import names, and
 * at most one forward chain per page. No guest memory is changed here. */
static uint32_t le16(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
    return le16(p) | (le16(p + 2) << 16);
}

static uint64_t le64(const uint8_t *p) {
    return le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static int zeros(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) if (p[i]) return 0;
    return 1;
}

static int within(uint64_t base, uint64_t size, uint64_t at, uint64_t n) {
    return at >= base && at - base <= size && n <= size - (at - base);
}

/* Never resolve into headers, padding, linkedit, or another image. */
static int region(const mp_image *image, uint64_t address) {
    if (!mapped(image, address)) return 0;
    if (!(address & 3) && within(image->text_addr, image->text_size, address, 4)) return 1;
    return within(image->data_addr, image->data_size, address, 1) ? 2 : 0;
}

/* Apply a two's-complement 64-bit import addend without signed overflow,
 * implementation-defined conversion, or silent address wrapping. */
static int adjust(uint64_t address, uint64_t addend, uint64_t *result) {
    if (addend >> 63) {
        const uint64_t magnitude = ~addend + 1;
        if (address < magnitude) return 0;
        *result = address - magnitude;
    } else {
        if (addend > UINT64_MAX - address) return 0;
        *result = address + addend;
    }
    return 1;
}

typedef struct {
    uint64_t address, addend;
    int used;
} import_entry;

typedef struct {
    const mp_image *image, *dependency;
    import_entry imports[MAX_FIXUPS];
    size_t count, got_slots;
} chains;

static int imports(chains *c, cursor blob, size_t start, size_t names, uint32_t format) {
    const size_t stride = format == 1 ? 4 : format == 2 ? 8 : format == 3 ? 16 : 0;
    if (!stride || names - start != stride * c->count) return 0;
    cursor pool = {blob.p + names, blob.left - names};
    for (size_t i = 0; i < c->count; ++i) {
        const uint8_t *at = blob.p + start + i * stride;
        const uint32_t flags = le32(at);
        /* Exactly library ordinal 1; no weak imports or reserved bits. */
        if (format == 3 ? flags != 1 : (flags & 511u) != 1) return 0;
        const uint32_t off = format == 3 ? le32(at + 4) : flags >> 9;
        if (off != (size_t)(pool.p - (blob.p + names))) return 0;
        import_entry *entry = &c->imports[i];
        const char *symbol = name(&pool);
        if (!symbol || !mp_link_export(c->dependency, symbol, &entry->address) ||
            !region(c->dependency, entry->address)) return 0;
        if (format == 2) {
            entry->addend = le32(at + 4);
            if (entry->addend >> 31) entry->addend |= UINT64_C(0xffffffff00000000);
        }
        if (format == 3) entry->addend = le64(at + 8);
    }
    return pool.left <= 7 && zeros(pool.p, pool.left);
}

static int resolve(chains *c, uint64_t raw, uint32_t format, uint64_t *target) {
    if (raw >> 63) {
        const size_t index = (size_t)(raw & 0xffffffu);
        /* Formats 2/6 use an unsigned inline byte. LLD uses either this
         * field or the signed imports-table addend, never both. */
        const uint64_t immediate = (raw >> 24) & 255u;
        if (((raw >> 32) & 0x7ffffu) || index >= c->count) return 0;
        import_entry *entry = &c->imports[index];
        if ((immediate && entry->addend) ||
            !adjust(entry->address, immediate ? immediate : entry->addend, target) ||
            region(c->dependency, *target) != region(c->dependency, entry->address))
            return 0;
        entry->used = 1;
        return 1;
    }
    /* Untagged targets only: reject both high8 and reserved bits. */
    if ((raw >> 36) & 0x7fffu) return 0;
    const uint64_t base = format == 2 ? c->image->slide : c->image->base;
    const uint64_t delta = raw & UINT64_C(0xfffffffff);
    if (delta > UINT64_MAX - base) return 0;
    *target = base + delta;
    return region(c->image, *target) != 0;
}

static int page_chain(plan *p, chains *c, const mp_image_segment *s, uint32_t format,
                      uint64_t page, uint32_t page_size, uint32_t start) {
    const mp_image *image = c->image;
    /* The encoding has four-byte stride units. Our fixture uses naturally
     * aligned eight-byte slots only, never packed or overlapping pointers. */
    for (uint32_t offset = start; ; ) {
        if ((offset & 7u) || offset > page_size - 8) return 0;
        const uint64_t at = page + offset;
        if (at > SIZE_MAX - 7 || !within(0, s->filesize, at, 8) ||
            !within(0, s->vmsize, at, 8) || at > UINT64_MAX - s->vmaddr) return 0;
        const uint64_t va = s->vmaddr + at;
        const int got = within(image->got_addr, image->got_size, va, 8);
        if (!got && !within(image->data_addr, image->data_size, va, 8)) return 0;
        const uint64_t raw = le64(s->bytes + (size_t)at);
        uint64_t target;
        if ((got && !(raw >> 63)) || !resolve(c, raw, format, &target) ||
            !append(p, image, s, at, 1, target)) return 0;
        if (got) ++c->got_slots;
        const uint32_t next = (uint32_t)((raw >> 51) & 0xfffu);
        if (!next) return 1;
        offset += next * 4u; /* Bounded by one page plus a 12-bit step. */
    }
}

static int decode_chains(plan *p, const mp_image *image, const mp_image *dependency) {
    cursor blob;
    if (image->rebase.size || image->bind.size || !image->exports.size ||
        !stream(image, image->chained, &blob) || blob.left < 32) return 0;
    const uint8_t *h = blob.p;
    const size_t starts = le32(h + 4), imp = le32(h + 8), symbols = le32(h + 12);
    chains c = {.image = image, .dependency = dependency, .count = le32(h + 16)};
    if (le32(h) || starts != 32 || !zeros(h + 24, 8) ||
        imp < starts || imp > symbols || symbols > blob.left ||
        c.count > MAX_FIXUPS || (dependency ? !c.count : c.count != 0) ||
        !imports(&c, blob, imp, symbols, le32(h + 20))) return 0;

    const size_t table = 4 + 4 * image->segment_count;
    const size_t size = imp - starts;
    const uint8_t *entries = h + starts;
    size_t pos = (table + 7u) & ~(size_t)7;
    if (pos > size || le32(entries) != image->segment_count ||
        !zeros(entries + table, pos - table)) return 0;
    for (size_t i = 0; i < image->segment_count; ++i) {
        const uint32_t off = le32(entries + 4 + 4 * i);
        if (!off) continue;
        if (off != pos || size - pos < 24) return 0;
        const mp_image_segment *s = &image->segments[i];
        const uint8_t *info = entries + pos;
        const uint32_t page_size = le16(info + 4), format = le16(info + 6);
        const uint32_t pages = le16(info + 20);
        const size_t length = 22 + 2 * pages;
        const size_t padded = (length + 7u) & ~(size_t)7;
        if (!s->bytes || s->initprot != (MP_IMAGE_R | MP_IMAGE_W) ||
            s->maxprot != s->initprot || s->vmaddr < image->base ||
            le64(info + 8) != s->vmaddr - image->base || le32(info + 16) ||
            (format != 2 && format != 6) || (page_size != 4096 && page_size != 16384) ||
            !pages || (uint64_t)(pages - 1) * page_size >= s->filesize ||
            padded > size - pos || le32(info) != padded ||
            !zeros(info + length, padded - length)) return 0;
        for (uint32_t j = 0; j < pages; ++j) {
            const uint32_t first = le16(info + 22 + 2 * j);
            if (first == 0xffffu && j + 1 < pages) continue;
            if (!page_chain(p, &c, s, format, (uint64_t)j * page_size, page_size, first))
                return 0;
        }
        pos += padded;
    }
    for (size_t i = 0; i < c.count; ++i)
        if (!c.imports[i].used) return 0;
    return pos == size && image->got_size == c.got_slots * 8;
}

static int failure(char *error, size_t capacity, const char *reason, const char *detail) {
    if (error && capacity) (void)snprintf(error, capacity, "%s%s", reason, detail);
    return 0;
}

int mp_link_pair(mp_image *app, mp_image *dylib, char *error, size_t capacity) {
    if (error && capacity) *error = 0;
    if (!app || app->filetype != MP_IMAGE_EXECUTE || app->dependency_count != 1 ||
        app->segment_count > MP_IMAGE_SEGMENTS || !app->dependencies[0][0] ||
        !memchr(app->dependencies[0], 0, sizeof app->dependencies[0]))
        return failure(error, capacity, "expected one private dependency", "");
    if (!dylib || !memchr(dylib->install_name, 0, sizeof dylib->install_name) ||
        strcmp(app->dependencies[0], dylib->install_name))
        return failure(error, capacity, "missing library: ", app->dependencies[0]);
    if (dylib->filetype != MP_IMAGE_DYLIB || dylib->segment_count > MP_IMAGE_SEGMENTS ||
        dylib->dependency_count || dylib->bind.size || dylib->weak_bind.size ||
        dylib->lazy_bind.size || app->lazy_bind.size || app->weak_bind.size)
        return failure(error, capacity, "unsupported dependency or bind format", "");

    if (app->linked || dylib->linked || app->sealed || dylib->sealed)
        return failure(error, capacity, "linking requires two fresh unsealed images", "");
    plan p = {0};
    if (app->chained.size || dylib->chained.size) {
        if (!decode_chains(&p, dylib, NULL) || !decode_chains(&p, app, dylib))
            return failure(error, capacity, "invalid chained fixups or unresolved export: ",
                           dylib->install_name);
    } else {
        if (!decode(&p, dylib, NULL) || !decode(&p, app, NULL))
            return failure(error, capacity, "invalid rebase stream", "");
        const size_t before = p.count;
        if (!decode(&p, app, dylib) || p.count == before)
            return failure(error, capacity, "invalid bind or unresolved export: ", dylib->install_name);
    }

    /* The image owns every slot. All writes are validated before any commit. */
    for (size_t i = 0; i < p.count; ++i)
        for (unsigned j = 0; j < 8; ++j)
            p.items[i].slot[j] = (uint8_t)(p.items[i].value >> (8 * j));
    app->linked = dylib->linked = 1;
    return 1;
}
