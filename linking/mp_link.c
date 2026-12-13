#include "mp_link.h"

#include <stdio.h>
#include <string.h>

/* Classic LC_DYLD_INFO_ONLY subset for one small direct dependency.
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

    plan p = {0};
    if (!decode(&p, dylib, NULL) || !decode(&p, app, NULL))
        return failure(error, capacity, "invalid rebase stream", "");
    const size_t before = p.count;
    if (!decode(&p, app, dylib) || p.count == before)
        return failure(error, capacity, "invalid bind or unresolved export: ", dylib->install_name);

    /* The image owns every slot. All writes are validated before any commit. */
    for (size_t i = 0; i < p.count; ++i)
        for (unsigned j = 0; j < 8; ++j)
            p.items[i].slot[j] = (uint8_t)(p.items[i].value >> (8 * j));
    return 1;
}
