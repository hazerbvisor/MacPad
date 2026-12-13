#include "mp_image.h"

#include <stdlib.h>
#include <string.h>

/* Bounded reader for our LLVM-linked ARM64 macOS fixtures, not a system loader.
 * Load-command layouts: XNU EXTERNAL_HEADERS/mach-o/loader.h. All guest bytes
 * live in ordinary data buffers. No host code is mapped or called from them. */
enum { BYTE_LIMIT = 4 * 1024 * 1024, COMMAND_LIMIT = 128, SECTION_LIMIT = 128 };

static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t u64(const uint8_t *p) {
    return u32(p) | (uint64_t)u32(p + 4) << 32;
}

static int contains(uint64_t base, uint64_t size, uint64_t start, uint64_t len) {
    return start >= base && start - base <= size && len <= size - (start - base);
}

static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a < b ? b - a < n : a - b < m);
}

static int named(const uint8_t *field, const char *name) {
    char fixed[16] = {0};
    memcpy(fixed, name, strlen(name)); /* Internal names are at most 16 bytes. */
    return memcmp(field, fixed, sizeof fixed) == 0;
}

typedef struct {
    uint64_t text_off, text_size, entry_off, thread_pc;
    const mp_image_segment *linkedit;
    size_t total, header_end;
    int main, dyld_info, build, uuid;
} parse_state;

static int section(mp_image *image, parse_state *st, const mp_image_segment *seg,
                   const uint8_t *p, uint64_t *previous_end) {
    const uint64_t addr = u64(p + 32), len = u64(p + 40);
    const uint32_t off = u32(p + 48), align = u32(p + 52), type = u32(p + 64) & 255u;
    const uint64_t raw = seg->vmaddr - image->slide;
    if (memcmp(p + 16, seg->name, 16) || align > 20 || addr % (UINT64_C(1) << align) ||
        addr < *previous_end || !contains(raw, seg->vmsize, addr, len) ||
        u32(p + 56) || u32(p + 60)) return 0;
    *previous_end = addr + len;

    if (image->bootstrap) {
        /* A single regular, file-backed section per non-linkedit segment.
         * No unmodeled attributes, relocations, TLS, or section aliases. */
        const int text = !strcmp(seg->name, "__TEXT");
        const int constant = !strcmp(seg->name, "__DATA_CONST");
        if (!named(p, text ? "__text" : constant ? "__const" : "__data") ||
            !len || u32(p + 64) != (text ? UINT32_C(0x80000400) : 0u) ||
            u32(p + 68) || u32(p + 72) || u32(p + 76)) return 0;
        if (constant) {
            if ((addr & 7) || (len & 7)) return 0;
            image->const_addr = addr + image->slide;
            image->const_size = len;
        }
    }

    if (type == 1) /* S_ZEROFILL: must be wholly in the zero-extended tail. */
        return !off && addr - raw >= seg->filesize && (seg->initprot & MP_IMAGE_W) &&
               !named(p, "__text") && !named(p, "__data") && !named(p, "__got") &&
               !named(p, "__mod_init_func") && !named(p, "__init_offsets");
    if (off < st->header_end || !contains(seg->fileoff, seg->filesize, off, len) ||
        off - seg->fileoff != addr - raw) return 0;
    if (named(p, "__text")) {
        if (strcmp(seg->name, "__TEXT") || st->text_size || type || !len ||
            (addr & 3) || (len & 3)) return 0;
        st->text_off = off;
        st->text_size = len;
    }
    if (named(p, "__data")) {
        if (type || !(seg->initprot & MP_IMAGE_W) || !len || image->data_size) return 0;
        image->data_addr = addr + image->slide;
        image->data_size = len;
    }
    if (named(p, "__got")) {
        if (type != 6 || !(seg->initprot & MP_IMAGE_W) || !len || image->got_size ||
            (addr & 7) || (len & 7)) return 0;
        image->got_addr = addr + image->slide;
        image->got_size = len;
    }
    if (type == 0x16 || named(p, "__init_offsets")) {
        /* S_INIT_FUNC_OFFSETS: u32 offsets from this image's header. */
        if (type != 0x16 || !named(p, "__init_offsets") || strcmp(seg->name, "__TEXT") ||
            image->init_count || (addr & 3) || (len & 3) || !len || len > 4 * 64) return 0;
        image->init_addr = addr + image->slide;
        image->init_count = (size_t)(len / 4);
        image->init_is_offset = 1;
        return 1;
    }
    if (type == 9 || named(p, "__mod_init_func")) {
        if (type != 9 || !named(p, "__mod_init_func") || image->init_count ||
            !(seg->initprot & MP_IMAGE_W) || (addr & 7) || (len & 7) ||
            !len || len > 8 * 64) return 0;
        image->init_addr = addr + image->slide;
        image->init_count = (size_t)(len / 8);
    }
    /* No lazy or TLS sections. */
    return type == 0 || type == 2 || type == 6 || type == 9;
}

static int segment(mp_image *image, parse_state *st, const uint8_t *p, uint32_t n) {
    if (n < 72 || image->segment_count == MP_IMAGE_SEGMENTS) return 0;
    const uint32_t count = u32(p + 64), flags = u32(p + 68);
    if (count > SECTION_LIMIT || n != 72 + 80 * count) return 0;
    /* Pin segment ordinals for the opt-in self-rebasing probe. Only its
     * __DATA_CONST carries SG_READ_ONLY (read-only after guest fixups).
     * Segment bounds, exact access masks and overlaps are checked below. */
    if (image->bootstrap) {
        static const char *const order[] = {"__TEXT", "__DATA_CONST", "__DATA", "__LINKEDIT"};
        const size_t i = image->segment_count;
        if (i >= 4 || !named(p + 8, order[i]) ||
            count != (i == 3 ? 0u : 1u) || flags != (i == 1 ? 0x10u : 0u)) return 0;
    } else if (image->filetype == MP_IMAGE_DYLINKER &&
        !((named(p + 8, "__TEXT") && count == 1) ||
          (named(p + 8, "__LINKEDIT") && !count))) return 0;
    mp_image_segment *s = &image->segments[image->segment_count];
    memcpy(s->name, p + 8, 16);
    s->vmaddr = u64(p + 24);
    s->vmsize = u64(p + 32);
    s->fileoff = u64(p + 40);
    s->filesize = u64(p + 48);
    s->maxprot = u32(p + 56);
    s->initprot = u32(p + 60);
    if (!s->vmsize || s->filesize > s->vmsize ||
        !contains(0, image->size, s->fileoff, s->filesize) ||
        s->maxprot != s->initprot || (s->vmaddr & 4095) || (s->fileoff & 4095))
        return 0;
    if (named(p + 8, "__PAGEZERO")) {
        if (image->filetype != MP_IMAGE_EXECUTE || image->segment_count ||
            s->vmaddr || s->fileoff || s->filesize || s->initprot || flags ||
            count || s->vmsize > (UINT64_C(1) << 32)) return 0;
        ++image->segment_count; /* Preserve classic dyld segment numbering. */
        return 1;
    }
    if (s->vmsize > BYTE_LIMIT - st->total ||
        s->vmaddr > UINT64_MAX - image->slide) return 0;
    s->vmaddr += image->slide;
    if (s->vmsize > UINT64_MAX - s->vmaddr) return 0;
    st->total += (size_t)s->vmsize;
    for (size_t i = 0; i < image->segment_count; ++i) {
        const mp_image_segment *a = &image->segments[i];
        if (!strcmp(a->name, s->name) ||
            overlap(a->vmaddr, a->vmsize, s->vmaddr, s->vmsize) ||
            overlap(a->fileoff, a->filesize, s->fileoff, s->filesize)) return 0;
    }
    if (flags && !(flags == 0x10 && named(p + 8, "__DATA_CONST"))) return 0;
    if (named(p + 8, "__TEXT")) {
        if (s->initprot != (MP_IMAGE_R | MP_IMAGE_X) || s->fileoff ||
            s->filesize < st->header_end) return 0;
        image->base = s->vmaddr;
    } else if (named(p + 8, "__LINKEDIT")) {
        if (s->initprot != MP_IMAGE_R || count || !s->filesize) return 0;
        st->linkedit = s;
    } else if (named(p + 8, "__DATA") || named(p + 8, "__DATA_CONST")) {
        if (s->initprot != (MP_IMAGE_R | MP_IMAGE_W)) return 0;
    } else return 0;
    uint64_t previous_end = 0;
    for (uint32_t i = 0; i < count; ++i)
        if (!section(image, st, s, p + 72 + 80 * i, &previous_end)) return 0;
    ++image->segment_count;
    return 1;
}

static int copy_name(char *out, const uint8_t *p, uint32_t n, uint32_t min) {
    if (n < min) return 0;
    uint32_t off = u32(p + 8);
    if (off < min || off >= n) return 0;
    const uint8_t *end = memchr(p + off, 0, n - off);
    if (!end || end == p + off || (size_t)(end - (p + off)) >= MP_IMAGE_NAME) return 0;
    memcpy(out, p + off, (size_t)(end - (p + off)) + 1);
    return 1;
}

/* XNU mach/arm/{thread_status,_structs}.h: ARM_THREAD_STATE64 is 68
 * little-endian u32 words. After 29 GPRs, FP, LR and SP comes the unslid PC.
 * The harness creates SP and the register file; never silently ignore a
 * request to initialize additional state or consume a second flavor. */
static int unixthread(parse_state *st, const uint8_t *p, uint32_t n) {
    enum { STATE = 16, PC = STATE + 32 * 8, WORDS = 68 };
    if (st->thread_pc || n != STATE + WORDS * 4 || u32(p + 8) != 6 ||
        u32(p + 12) != WORDS || u64(p + PC + 8)) return 0;
    for (size_t i = STATE; i < PC; i += 8)
        if (u64(p + i)) return 0;
    st->thread_pc = u64(p + PC);
    return st->thread_pc && !(st->thread_pc & 3);
}

static int command(mp_image *image, parse_state *st, const uint8_t *p, uint32_t n) {
    const uint32_t cmd = u32(p);
    if (image->filetype == MP_IMAGE_DYLINKER) {
        if (cmd == 0x05) return unixthread(st, p, n); /* LC_UNIXTHREAD */
        if (cmd == 0x0f) { /* LC_ID_DYLINKER: canonical, NUL-padded guest ID. */
            static const char id[20] = "/usr/lib/dyld";
            if (image->install_name[0] || n != 32 || u32(p + 8) != 12 ||
                memcmp(p + 12, id, sizeof id)) return 0;
            memcpy(image->install_name, id, sizeof id);
            return 1;
        }
        if (image->bootstrap && cmd == 0x1b) { /* One non-null LC_UUID. */
            static const uint8_t zero[16] = {0};
            if (n != 24 || st->uuid || !memcmp(p + 8, zero, 16)) return 0;
            st->uuid = 1;
            memcpy(image->uuid, p + 8, 16);
            return 1;
        }
        if (cmd != 0x19 && cmd != 0x32 &&
            !(image->bootstrap && cmd == 0x80000034u)) return 0;
    }
    switch (cmd) {
    case 0x19: return segment(image, st, p, n); /* LC_SEGMENT_64 */
    case 0x80000028u: /* LC_MAIN */
        if (n != 24 || st->main || u64(p + 16)) return 0;
        st->entry_off = u64(p + 8);
        st->main = 1;
        return 1;
    case 0x80000022u: /* LC_DYLD_INFO_ONLY */
    case 0x22: {
        if (n != 48 || st->dyld_info || image->chained.size || image->exports.size)
            return 0;
        st->dyld_info = 1;
        mp_image_span *spans[] = { &image->rebase, &image->bind, &image->weak_bind,
                                   &image->lazy_bind, &image->exports };
        for (size_t i = 0; i < 5; ++i) {
            spans[i]->offset = u32(p + 8 + i * 8);
            spans[i]->size = u32(p + 12 + i * 8);
        }
        return 1;
    }
    case 0x80000033u: /* LC_DYLD_EXPORTS_TRIE */
    case 0x80000034u: { /* LC_DYLD_CHAINED_FIXUPS */
        /* linkedit_data_command; validate provenance once all segments are
         * known. The fixture pair always has a trie and a fixups header. */
        const int chains = u32(p) == 0x80000034u;
        mp_image_span *slot = chains ? &image->chained : &image->exports;
        if (n != 16 || st->dyld_info || slot->size) return 0;
        *slot = (mp_image_span){u32(p + 8), u32(p + 12)};
        return slot->size >= (chains ? 28u : 2u);
    }
    case 0x0c: /* LC_LOAD_DYLIB */
        if (image->dependency_count == MP_IMAGE_DEPENDENCIES) return 0;
        return copy_name(image->dependencies[image->dependency_count++], p, n, 24);
    case 0x0d: /* LC_ID_DYLIB */
        return !image->install_name[0] && copy_name(image->install_name, p, n, 24);
    case 0x0e: /* LC_LOAD_DYLINKER: metadata, never a path to open. */
        return image->filetype == MP_IMAGE_EXECUTE && !image->interpreter[0] &&
               copy_name(image->interpreter, p, n, 12) &&
               !strcmp(image->interpreter, "/usr/lib/dyld");
    case 0x32: /* LC_BUILD_VERSION */
        if (n < 24 || st->build || u32(p + 8) != 1 || !u32(p + 12) ||
            u32(p + 20) != (n - 24) / 8) return 0;
        st->build = 1;
        return 1;
    /* Do not consume symbols, debugging information, or signatures. */
    case 0x02: /* LC_SYMTAB */
        return n == 24 && contains(0, image->size, u32(p + 8), (uint64_t)16 * u32(p + 12)) &&
               contains(0, image->size, u32(p + 16), u32(p + 20));
    case 0x0b: return n == 80; /* LC_DYSYMTAB */
    case 0x1b: return n == 24; /* LC_UUID */
    case 0x1d: case 0x26: case 0x29: /* Signature, function starts, data in code. */
        return n == 16 && contains(0, image->size, u32(p + 8), u32(p + 12));
    default: return 0;
    }
}

static int valid_spans(const mp_image *image, const mp_image_segment *link) {
    const mp_image_span spans[] = { image->rebase, image->bind, image->weak_bind,
                                    image->lazy_bind, image->exports, image->chained };
    for (size_t i = 0; i < sizeof spans / sizeof *spans; ++i) {
        const mp_image_span s = spans[i];
        if (!s.size && !s.offset) continue;
        if (!contains(link->fileoff, link->filesize, s.offset, s.size)) return 0;
        for (size_t j = 0; j < i; ++j)
            if (overlap(spans[j].offset, spans[j].size, s.offset, s.size)) return 0;
    }
    return 1;
}

static int parse(mp_image *image) {
    const uint8_t *file = image->file;
    if (!file || image->size < 32 || image->size > BYTE_LIMIT || (image->slide & 4095) ||
        u32(file) != 0xfeedfacfu || u32(file + 4) != 0x0100000cu ||
        u32(file + 8) != 0 || u32(file + 28) != 0) return 0;
    image->filetype = u32(file + 12);
    if (image->bootstrap && image->filetype != MP_IMAGE_DYLINKER) return 0;
    if (image->filetype == MP_IMAGE_DYLINKER) {
        if (u32(file + 24) != 1) return 0; /* MH_NOUNDEFS only. */
    } else if (image->filetype != MP_IMAGE_EXECUTE && image->filetype != MP_IMAGE_DYLIB)
        return 0;
    const uint32_t count = u32(file + 16), span = u32(file + 20);
    if (!count || count > COMMAND_LIMIT || span > image->size - 32) return 0;
    parse_state st = {0};
    st.header_end = 32 + span;
    size_t off = 32;
    for (uint32_t i = 0; i < count; ++i) {
        if (st.header_end - off < 8) return 0;
        const uint32_t n = u32(file + off + 4);
        if (n < 8 || (n & 7) || n > st.header_end - off ||
            !command(image, &st, file + off, n)) return 0;
        off += n;
    }
    if (off != st.header_end || !st.text_size || !st.linkedit || !st.build ||
        !valid_spans(image, st.linkedit)) return 0;
    /* __TEXT has file offset zero and validated bounds, so this cannot wrap. */
    image->text_addr = image->base + st.text_off;
    image->text_size = st.text_size;
    if (image->filetype == MP_IMAGE_DYLINKER) {
        if (image->bootstrap && (!st.uuid || image->segment_count != 4 ||
            !image->const_size || !image->data_size || !image->chained.size)) return 0;
        /* LC_UNIXTHREAD carries a preferred virtual address, not an LC_MAIN
         * file offset. Add the slide once, even for a nonzero preferred VM. */
        if (!image->install_name[0] || !st.thread_pc ||
            st.thread_pc > UINT64_MAX - image->slide ||
            !contains(image->text_addr, image->text_size, st.thread_pc + image->slide, 4))
            return 0;
        image->entry = st.thread_pc + image->slide;
        return 1;
    }
    if (!st.dyld_info && (!image->chained.size || !image->exports.size)) return 0;
    if (image->init_is_offset) {
        if (!image->chained.size) return 0;
        /* section() proved this entire table is file-backed in __TEXT.
         * Reject header, padding, and partial or unaligned instruction targets. */
        const uint8_t *table = file + (size_t)(image->init_addr - image->base);
        for (size_t i = 0; i < image->init_count; ++i) {
            const uint32_t target = u32(table + i * 4);
            if ((target & 3) || !contains(st.text_off, st.text_size, target, 4)) return 0;
        }
    }
    if (image->filetype == MP_IMAGE_DYLIB)
        return image->install_name[0] && !st.main;
    if (!st.main || !image->interpreter[0] || image->install_name[0] || (st.entry_off & 3) ||
        !contains(st.text_off, st.text_size, st.entry_off, 4)) return 0;
    image->entry = image->base + st.entry_off;
    return 1;
}

static int open_image(mp_image *out, const uint8_t *file, size_t size,
                      uint64_t slide, int bootstrap) {
    if (!out) return 0;
    *out = (mp_image){ .file = file, .size = size, .slide = slide, .bootstrap = bootstrap };
    if (!parse(out)) {
        *out = (mp_image){0};
        return 0;
    }
    for (size_t i = 0; i < out->segment_count; ++i) {
        mp_image_segment *s = &out->segments[i];
        if (!s->initprot) continue;
        s->bytes = calloc(1, (size_t)s->vmsize);
        if (!s->bytes) {
            mp_image_close(out);
            return 0;
        }
        memcpy(s->bytes, file + s->fileoff, (size_t)s->filesize);
    }
    return 1;
}

int mp_image_open(mp_image *out, const uint8_t *file, size_t size, uint64_t slide) {
    return open_image(out, file, size, slide, 0);
}

int mp_image_open_bootstrap(mp_image *out, const uint8_t *file, size_t size, uint64_t slide) {
    return open_image(out, file, size, slide, 1);
}

void mp_image_close(mp_image *image) {
    if (!image) return;
    for (size_t i = 0; i < image->segment_count; ++i) free(image->segments[i].bytes);
    *image = (mp_image){0};
}

void mp_image_seal(mp_image *image) {
    if (!image || !image->file || image->sealed) return;
    for (size_t i = 0; i < image->segment_count; ++i) {
        mp_image_segment *s = &image->segments[i];
        if (!strcmp(s->name, "__DATA_CONST")) {
            s->initprot &= ~(uint32_t)MP_IMAGE_W;
            s->maxprot &= ~(uint32_t)MP_IMAGE_W;
        }
    }
    image->sealed = 1;
}

static int transfer(mp_image *image, uint64_t address, uint8_t *bytes, size_t length,
                    uint32_t permission) {
    if (!image || !bytes || !length) return 0;
    for (size_t i = 0; i < image->segment_count; ++i) {
        const mp_image_segment *s = &image->segments[i];
        if (!s->bytes || !(s->initprot & s->maxprot & permission) ||
            !contains(s->vmaddr, s->vmsize, address, length)) continue;
        uint8_t *guest = s->bytes + (size_t)(address - s->vmaddr);
        if (permission == MP_IMAGE_W) memcpy(guest, bytes, length);
        else memcpy(bytes, guest, length);
        return 1;
    }
    return 0;
}

int mp_image_read(void *image, uint64_t address, uint8_t *bytes, size_t length) {
    return transfer(image, address, bytes, length, MP_IMAGE_R);
}

int mp_image_write(void *context, uint64_t address, uint8_t *bytes, size_t length) {
    mp_image *image = context;
    if (image && image->bootstrap &&
        !contains(image->data_addr, image->data_size, address, length) &&
        (image->sealed || !contains(image->const_addr, image->const_size, address, length)))
        return 0;
    return transfer(image, address, bytes, length, MP_IMAGE_W);
}

int mp_image_fetch(void *context, uint64_t address, uint8_t *bytes, size_t length) {
    mp_image *image = context;
    if (!image || (!image->sealed && !image->bootstrap) ||
        !contains(image->text_addr, image->text_size, address, length)) return 0;
    return transfer(image, address, bytes, length, MP_IMAGE_X);
}
