#include "mp_bootplan.h"

#include <string.h>

enum {
    ARM64 = 0x0100000c, MACOS = 1, DYLINKER = 7, NOUNDEFS = 1,
    DYLDLINK = 4, PIE = 0x200000, FIXUPS_HEADER = 28,
    R = MP_BOOTPLAN_R, RW = R | MP_BOOTPLAN_W, RX = R | MP_BOOTPLAN_X
};

static int contains(uint64_t base, uint64_t size, uint64_t start, uint64_t length) {
    return length && start >= base && start - base < size &&
           length <= size - (start - base);
}

static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a <= b ? b - a < n : a - b < m);
}

static mp_bootplan_status identity(const mp_bootplan_pin *pin, const mp_bootplan_image *im) {
    const uint8_t zero[32] = {0};
    if (im->from_cache || (im->header_flags & UINT32_C(0x80000000)) ||
        !memcmp(pin->cache_uuid, zero, 16) || !memcmp(pin->cache_uuid, pin->uuid, 16))
        return MP_BOOTPLAN_CACHE;
    if (!memcmp(pin->uuid, zero, 16) || !memcmp(pin->sha256, zero, 32) ||
        memcmp(pin->uuid, im->uuid, 16) || memcmp(pin->sha256, im->sha256, 32) ||
        pin->file_size != im->file_size || im->cputype != ARM64 || im->cpusubtype ||
        im->platform != MACOS || im->filetype != DYLINKER ||
        !(im->header_flags & NOUNDEFS) || (im->header_flags & ~(uint32_t)(NOUNDEFS | DYLDLINK | PIE)))
        return MP_BOOTPLAN_IDENTITY;
    return MP_BOOTPLAN_OK;
}

static mp_bootplan_status layout(const mp_bootplan_pin *pin, const mp_bootplan_image *im,
                                 uint64_t slide, mp_bootplan *plan) {
    const uint32_t page = pin->page_size;
    if (page != 4096 && page != 16384) return MP_BOOTPLAN_LAYOUT;
    if (!pin->cache_start || !pin->cache_size || pin->cache_start % page ||
        pin->cache_size % page || pin->cache_size > UINT64_MAX - pin->cache_start)
        return MP_BOOTPLAN_CACHE;
    if (slide % page || pin->max_slide % page || slide > pin->max_slide)
        return MP_BOOTPLAN_SLIDE;
    if (im->count < 4 || im->count > MP_BOOTPLAN_SEGMENTS || !im->file_size ||
        im->file_size > MP_BOOTPLAN_BYTES) return MP_BOOTPLAN_LIMIT;
    if (im->segments[0].vmaddr != pin->preferred_base) return MP_BOOTPLAN_IDENTITY;

    uint64_t total = 0;
    int mutable = 0, lockdown = 0;
    for (size_t i = 0; i < im->count; ++i) {
        mp_bootplan_segment s = im->segments[i];
        const mp_bootplan_role expected = !i ? MP_BOOTPLAN_TEXT :
            i + 1 == im->count ? MP_BOOTPLAN_LINKEDIT : MP_BOOTPLAN_DATA;
        if (s.role != expected || !s.vmsize || s.vmaddr % page || s.vmsize % page)
            return MP_BOOTPLAN_LAYOUT;
        if (s.vmsize > MP_BOOTPLAN_BYTES - total) return MP_BOOTPLAN_LIMIT;
        total += s.vmsize;
        if (s.vmaddr > UINT64_MAX - pin->max_slide ||
            s.vmsize > UINT64_MAX - (s.vmaddr + pin->max_slide)) return MP_BOOTPLAN_SLIDE;
        s.vmaddr += slide;
        if (!s.vmaddr) return MP_BOOTPLAN_LAYOUT;
        if (overlap(s.vmaddr, s.vmsize, pin->cache_start, pin->cache_size))
            return MP_BOOTPLAN_CACHE;

        const unsigned prot = !i ? RX : expected == MP_BOOTPLAN_LINKEDIT ? R : RW;
        if (s.initprot != prot || s.maxprot != prot ||
            (s.flags && (s.role != MP_BOOTPLAN_DATA || s.flags != MP_BOOTPLAN_SG_READ_ONLY)))
            return MP_BOOTPLAN_ACCESS;
        if (s.role == MP_BOOTPLAN_DATA) {
            if (s.flags) lockdown = 1;
            else mutable = 1;
        }
        if (s.fileoff % page || s.filesize > s.vmsize ||
            s.fileoff > im->file_size || s.filesize > im->file_size - s.fileoff ||
            (!s.filesize && (s.fileoff || s.role != MP_BOOTPLAN_DATA || s.flags)))
            return MP_BOOTPLAN_FILE;
        for (size_t j = 0; j < i; ++j) {
            const mp_bootplan_segment *prev = &plan->segments[j];
            if (overlap(s.vmaddr, s.vmsize, prev->vmaddr, prev->vmsize) ||
                overlap(s.fileoff, s.filesize, prev->fileoff, prev->filesize))
                return MP_BOOTPLAN_OVERLAP;
        }
        plan->segments[i] = s;
    }
    if (!mutable || !lockdown) return MP_BOOTPLAN_LAYOUT;

    const mp_bootplan_segment *text = &plan->segments[0];
    if (text->fileoff || im->header_size < 32 || im->header_size % 8 ||
        im->text_offset < im->header_size || im->text_offset % 4 || im->text_size % 4 ||
        !contains(0, text->filesize, im->text_offset, im->text_size) ||
        im->text_addr != pin->preferred_base + im->text_offset ||
        im->entry % 4 || !contains(im->text_addr, im->text_size, im->entry, 4))
        return MP_BOOTPLAN_ENTRY;
    const mp_bootplan_segment *link = &plan->segments[im->count - 1];
    if (im->fixups_size < FIXUPS_HEADER || im->fixups_offset % 4 ||
        !contains(link->fileoff, link->filesize, im->fixups_offset, im->fixups_size))
        return MP_BOOTPLAN_FIXUPS;

    /* vmaddr + vmsize + max_slide fits for every range; all VAs below are
     * inside those ranges. Offsets stay relative to the same thin slice. */
    memcpy(plan->uuid, pin->uuid, 16);
    memcpy(plan->sha256, pin->sha256, 32);
    plan->count = im->count;
    plan->slide = slide;
    plan->entry = im->entry + slide;
    plan->text_addr = im->text_addr + slide;
    plan->text_size = im->text_size;
    plan->fixups_addr = link->vmaddr + (im->fixups_offset - link->fileoff);
    plan->fixups_size = im->fixups_size;
    return MP_BOOTPLAN_OK;
}

mp_bootplan_status mp_bootplan_check(const mp_bootplan_pin *pin,
                                     const mp_bootplan_image *image,
                                     uint64_t slide, mp_bootplan *out) {
    if (!out) return MP_BOOTPLAN_ARGUMENT;
    *out = (mp_bootplan){0};
    if (!pin || !image) return MP_BOOTPLAN_ARGUMENT;
    mp_bootplan_status code = identity(pin, image);
    if (code == MP_BOOTPLAN_OK) code = layout(pin, image, slide, out);
    if (code != MP_BOOTPLAN_OK) *out = (mp_bootplan){0};
    return code;
}

int mp_bootplan_can_fetch(const mp_bootplan *plan, uint64_t address) {
    return plan && plan->count && plan->count <= MP_BOOTPLAN_SEGMENTS && !(address & 3) &&
           contains(plan->text_addr, plan->text_size, address, 4);
}

static const mp_bootplan_segment *writable(const mp_bootplan *plan, uint64_t address,
                                           uint64_t length) {
    if (!plan || plan->count > MP_BOOTPLAN_SEGMENTS) return NULL;
    for (size_t i = 0; i < plan->count; ++i) {
        const mp_bootplan_segment *s = &plan->segments[i];
        if (s->role == MP_BOOTPLAN_DATA && s->initprot == RW && s->maxprot == RW &&
            contains(s->vmaddr, s->vmsize, address, length)) return s;
    }
    return NULL;
}

int mp_bootplan_can_store(const mp_bootplan *plan, uint64_t address, uint64_t length) {
    return writable(plan, address, length) != NULL;
}

int mp_bootplan_slot(const mp_bootplan *plan, uint64_t address, uint64_t *file_offset) {
    const mp_bootplan_segment *s = writable(plan, address, 8);
    if (!file_offset || (address & 7) || !s || !contains(s->vmaddr, s->filesize, address, 8))
        return 0;
    *file_offset = s->fileoff + (address - s->vmaddr);
    return 1;
}

int mp_bootplan_lock(mp_bootplan *plan, uint64_t address, uint64_t length) {
    if (!plan || plan->count > MP_BOOTPLAN_SEGMENTS) return 0;
    for (size_t i = 0; i < plan->count; ++i) {
        mp_bootplan_segment *s = &plan->segments[i];
        if (s->role == MP_BOOTPLAN_DATA && s->flags == MP_BOOTPLAN_SG_READ_ONLY &&
            s->vmaddr == address && s->vmsize == length) {
            s->initprot = s->maxprot = R;
            return 1;
        }
    }
    return 0;
}
