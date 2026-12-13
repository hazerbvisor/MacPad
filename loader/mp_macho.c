#include "mp_macho.h"
#include <string.h>

/* Read fields by byte offset: the input need not be host-aligned, little
 * endian on the host, or backed by any system Mach-O declarations. */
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

static mp_macho_status parse_segment(const uint8_t *p, size_t length,
                                     size_t header_end, mp_macho_segment *s) {
    static const char text[16] = "__TEXT", data[16] = "__DATA";
    static const char code[16] = "__text", init[16] = "__data";
    const uint8_t *section = p + 72;
    int executable = memcmp(p + 8, text, 16) == 0;
    if (!executable && memcmp(p + 8, data, 16) != 0)
        return MP_MACHO_UNSUPPORTED;
    if (u32(p + 64) != 1 || u32(p + 68) != 0 ||
        memcmp(section + 16, p + 8, 16) != 0 ||
        memcmp(section, executable ? code : init, 16) != 0)
        return MP_MACHO_UNSUPPORTED;

    memcpy(s->name, p + 8, 16);
    s->vmaddr = u64(p + 24);
    s->vmsize = u64(p + 32);
    s->fileoff = u64(p + 40);
    s->filesize = u64(p + 48);
    s->maxprot = u32(p + 56);
    s->initprot = u32(p + 60);
    if (s->initprot != (executable ? 5u : 3u) || s->maxprot != s->initprot)
        return MP_MACHO_UNSUPPORTED;

    if (s->vmsize != MP_MACHO_PAGE_SIZE || s->vmaddr % MP_MACHO_PAGE_SIZE ||
        !contains(0, UINT64_C(1) << 48, s->vmaddr, s->vmsize) ||
        s->fileoff != (executable ? 0u : MP_MACHO_PAGE_SIZE) ||
        s->filesize > s->vmsize || !contains(0, length, s->fileoff, s->filesize))
        return MP_MACHO_BAD_RANGE;

    s->section_addr = u64(section + 32);
    s->section_size = u64(section + 40);
    s->section_offset = u32(section + 48);
    uint32_t alignment = u32(section + 52);
    if (alignment > 14 || s->section_addr % (UINT64_C(1) << alignment) ||
        !contains(s->vmaddr, s->vmsize, s->section_addr, s->section_size) ||
        !contains(s->fileoff, s->filesize, s->section_offset, s->section_size) ||
        s->section_addr - s->vmaddr != s->section_offset - s->fileoff ||
        s->section_offset < header_end)
        return MP_MACHO_BAD_RANGE;
    if (executable && (s->section_addr % 4 || s->section_size % 4 ||
                       s->section_size == 0))
        return MP_MACHO_BAD_RANGE;

    /* Only regular sections. No relocations, stubs, encryption or fixups. */
    if (u32(section + 56) || u32(section + 60) ||
        u32(section + 64) != (executable ? UINT32_C(0x80000400) : 0u) ||
        u32(section + 68) || u32(section + 72) || u32(section + 76))
        return MP_MACHO_UNSUPPORTED;
    return MP_MACHO_OK;
}

mp_macho_status mp_macho_parse(const uint8_t *bytes, size_t length,
                               mp_macho_image *out) {
    if (!out) return MP_MACHO_INVALID;
    *out = (mp_macho_image){0};
    if (!bytes) return MP_MACHO_INVALID;
    if (length < 32) return MP_MACHO_TRUNCATED;
    if (u32(bytes) != UINT32_C(0xfeedfacf) ||
        u32(bytes + 4) != UINT32_C(0x0100000c) || u32(bytes + 8) != 0 ||
        u32(bytes + 12) != 2 || u32(bytes + 24) || u32(bytes + 28))
        return MP_MACHO_UNSUPPORTED;

    uint32_t count = u32(bytes + 16), span = u32(bytes + 20);
    if (span > length - 32) return MP_MACHO_TRUNCATED;
    if (count != 4 || span != 2 * 152 + 2 * 24) return MP_MACHO_INVALID;
    size_t off = 32, end = off + span;
    mp_macho_image image = {0};
    const mp_macho_segment *text = NULL, *data = NULL;
    int have_main = 0, have_build = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (end - off < 8) return MP_MACHO_INVALID;
        const uint8_t *p = bytes + off;
        uint32_t cmd = u32(p), n = u32(p + 4);
        if (n < 8 || n % 8 || n > end - off) return MP_MACHO_INVALID;
        switch (cmd) {
        case 0x19: { /* LC_SEGMENT_64 with one section_64 */
            if (n != 152 || image.segment_count >= MP_MACHO_MAX_SEGMENTS)
                return MP_MACHO_INVALID;
            mp_macho_segment *s = &image.segments[image.segment_count++];
            mp_macho_status status = parse_segment(p, length, end, s);
            if (status != MP_MACHO_OK) return status;
            if (s->initprot == 5) {
                if (text) return MP_MACHO_INVALID;
                text = s;
            } else {
                if (data) return MP_MACHO_INVALID;
                data = s;
            }
            break;
        }
        case UINT32_C(0x80000028): /* LC_MAIN */
            if (n != 24 || have_main) return MP_MACHO_INVALID;
            if (u64(p + 16)) return MP_MACHO_UNSUPPORTED;
            image.entry_offset = u64(p + 8);
            have_main = 1;
            break;
        case 0x32: /* LC_BUILD_VERSION; PLATFORM_MACOS, zero tool records */
            if (n != 24 || have_build) return MP_MACHO_INVALID;
            if (u32(p + 8) != 1 || u32(p + 20)) return MP_MACHO_UNSUPPORTED;
            image.min_macos = u32(p + 12);
            image.sdk = u32(p + 16);
            if (!image.min_macos || image.min_macos > image.sdk)
                return MP_MACHO_INVALID;
            have_build = 1;
            break;
        default:
            return MP_MACHO_UNSUPPORTED;
        }
        off += n;
    }
    if (off != end || !text || !data || !have_main || !have_build)
        return MP_MACHO_INVALID;
    /* Both virtual mappings are exactly one aligned page. */
    if (data->vmaddr == text->vmaddr || length != data->fileoff + data->filesize)
        return MP_MACHO_BAD_RANGE;
    if (image.entry_offset % 4 ||
        !contains(text->section_offset, text->section_size, image.entry_offset, 4))
        return MP_MACHO_BAD_ENTRY;
    image.entry = text->vmaddr + image.entry_offset; /* __TEXT.fileoff == 0 */
    *out = image;
    return MP_MACHO_OK;
}

const char *mp_macho_strerror(mp_macho_status status) {
    switch (status) {
    case MP_MACHO_OK:          return "ok";
    case MP_MACHO_INVALID:     return "invalid argument or command layout";
    case MP_MACHO_TRUNCATED:   return "truncated header or load commands";
    case MP_MACHO_UNSUPPORTED: return "outside the MacPad fixture format";
    case MP_MACHO_BAD_RANGE:   return "invalid file or guest address range";
    case MP_MACHO_BAD_ENTRY:   return "entry is not an instruction in __text";
    default:                   return "unknown Mach-O metadata status";
    }
}
