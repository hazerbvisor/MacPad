#include "mp_chain_inventory.h"

/* A read-only bootstrap inventory, distinct from the app/dylib linker:
 * no imports, no host writes, no dependence on live guest pointer values.
 * Layout: mach-o/fixup-chains.h and LLD MachO/SyntheticSections.cpp. */
static uint32_t u16(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t u32(const uint8_t *p) {
    return u16(p) | (u16(p + 2) << 16);
}

static uint64_t u64(const uint8_t *p) {
    return u32(p) | ((uint64_t)u32(p + 4) << 32);
}

static int contains(uint64_t base, uint64_t length, uint64_t at, uint64_t n) {
    return at >= base && at - base <= length && n <= length - (at - base);
}

static int target_ok(const mp_image *im, uint64_t addr) {
    /* Interior byte addresses are insufficient: require a complete aligned
     * instruction or a complete aligned 32-bit datum in a real section. */
    return addr >= im->base && !(addr & 3) && addr <= UINT64_MAX - 3 &&
           (contains(im->text_addr, im->text_size, addr, 4) ||
            contains(im->const_addr, im->const_size, addr, 4) ||
            contains(im->data_addr, im->data_size, addr, 4));
}

static int walk_page(const mp_image *im, size_t index, uint64_t page,
                     uint32_t offset, mp_chain_inventory *report) {
    const mp_image_segment *s = &im->segments[index];
    const uint64_t section = index == 1 ? im->const_addr : im->data_addr;
    const uint64_t length = index == 1 ? im->const_size : im->data_size;
    for (;;) {
        if (report->count >= MP_CHAIN_SLOTS || (offset & 7) ||
            offset > report->page_size - 8) return 0;
        const uint64_t pos = page + offset; /* <= 1024 pages of 16 KiB. */
        if (!contains(0, s->filesize, pos, 8) || !contains(0, s->vmsize, pos, 8) ||
            pos > UINT64_MAX - s->vmaddr || !contains(section, length, s->vmaddr + pos, 8))
            return 0;

        /* read_records() bounded this entire segment against the file. */
        const uint64_t word = u64(im->file + (size_t)(s->fileoff + pos));
        if ((word >> 63) || ((word >> 36) & 0x7fffu)) return 0; /* bind/high8/reserved */
        const uint64_t value = word & UINT64_C(0xfffffffff);
        const uint64_t origin = report->pointer_format == 2 ? im->slide : im->base;
        if (value > UINT64_MAX - origin || !target_ok(im, origin + value)) return 0;
        report->slots[report->count++] = (mp_chain_slot){
            s->vmaddr + pos - im->base, origin + value - im->base
        };
        const uint32_t next = (uint32_t)((word >> 51) & 0xfffu);
        if (!next) return 1;
        offset += 4u * next; /* Forward only. Next iteration rejects overlaps. */
    }
}

static int read_records(const mp_image *im, const uint8_t *start, size_t size,
                        mp_chain_inventory *report) {
    /* Exactly four segment offsets plus zero padding; text and linkedit
     * can never own a pointer slot. Records follow in segment order. */
    if (size < 24 || u32(start) != 4 || u32(start + 4) || u32(start + 16) ||
        u32(start + 20)) return 0;
    size_t cursor = 24;
    for (size_t index = 1; index <= 2; ++index) {
        const uint32_t off = u32(start + 4 + 4 * index);
        if (!off) continue;
        if (off != cursor || size - cursor < 24) return 0;
        const uint8_t *info = start + cursor;
        const uint32_t page_size = u16(info + 4), format = u16(info + 6);
        const uint32_t pages = u16(info + 20);
        const size_t length = 22u + 2u * pages;
        const size_t padded = (length + 7u) & ~(size_t)7;
        const mp_image_segment *s = &im->segments[index];
        if ((page_size != 4096 && page_size != 16384) || (format != 2 && format != 6) ||
            (report->count && (page_size != report->page_size || format != report->pointer_format)) ||
            !pages || pages > 1024 || padded > size - cursor || u32(info) != padded ||
            s->vmaddr < im->base || s->vmsize > UINT64_MAX - s->vmaddr ||
            s->filesize > s->vmsize || !contains(0, im->size, s->fileoff, s->filesize) ||
            u64(info + 8) != s->vmaddr - im->base || u64(info + 8) % page_size ||
            u32(info + 16) || (uint64_t)(pages - 1) * page_size >= s->filesize) return 0;
        for (size_t i = length; i < padded; ++i) if (info[i]) return 0;
        report->page_size = page_size;
        report->pointer_format = format;
        for (uint32_t i = 0; i < pages; ++i) {
            const uint32_t first = u16(info + 22 + 2 * i);
            /* LLD omits trailing empty pages. No multi-start overflow lists. */
            if (first == 0xffff && i + 1 < pages) continue;
            if (!walk_page(im, index, (uint64_t)i * page_size, first, report)) return 0;
        }
        cursor += padded;
    }
    return report->count && cursor == size;
}

int mp_chain_inventory_read(const mp_image *im, mp_chain_inventory *out) {
    if (!out) return 0;
    *out = (mp_chain_inventory){0};
    if (!im || !im->file || !im->bootstrap || im->filetype != MP_IMAGE_DYLINKER ||
        im->segment_count != 4 || im->base < im->slide || im->dependency_count) return 0;
    const mp_image_segment *link = &im->segments[3];
    const size_t size = im->chained.size, off = im->chained.offset;
    if (size < 56 || size > 65536 || (off & 7) ||
        !contains(0, im->size, off, size) || !contains(link->fileoff, link->filesize, off, size))
        return 0;
    const uint8_t *h = im->file + off;
    /* Aligned v0 header, no imports, names, compression or trailing data. */
    if (u32(h) || u32(h + 4) != 32 || u32(h + 8) != size || u32(h + 12) != size ||
        u32(h + 16) || u32(h + 20) != 1 || u64(h + 24)) return 0;
    mp_chain_inventory local = {0};
    if (!read_records(im, h + 32, size - 32, &local)) return 0;
    *out = local;
    return 1;
}
