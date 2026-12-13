#include "mp_guestprotect.h"

#include <string.h>

enum { GUEST_MPROTECT = 74, GUEST_PROT_READ = 1 };

static uint64_t word(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8*i);
    return v;
}

int mp_guestprotect_init(mp_guestprotect *task, mp_image *im, mp_cpu *cpu) {
    if (!task) return 0;
    *task = (mp_guestprotect){0};
    mp_chain_inventory inv;
    if (!im || !cpu || !im->slide || im->sealed || !mp_chain_inventory_read(im, &inv))
        return 0;
    /* The bootstrap mapper pins SG_READ_ONLY on segment 1 only. Refuse
     * partial guest pages rather than rounding into another mapping. */
    const mp_image_segment *s = &im->segments[1];
    if ((s->vmaddr | s->vmsize) % inv.page_size ||
        s->initprot != (MP_IMAGE_R | MP_IMAGE_W) || s->maxprot != s->initprot)
        return 0;
    for (size_t i = 0; i < inv.count; ++i) {
        const uint64_t addr = im->base + inv.slots[i].slot_offset;
        /* Inventory pins each full slot to the file-backed bytes of one
         * data segment. Require its original, unpatched value on entry. */
        const mp_image_segment *seg = addr >= s->vmaddr && addr-s->vmaddr < s->vmsize
                                      ? s : &im->segments[2];
        uint8_t raw[8];
        if (!mp_image_read(im, addr, raw, 8) ||
            memcmp(raw, im->file + seg->fileoff + (addr-seg->vmaddr), 8)) return 0;
    }
    task->image = im;
    task->cpu = cpu;
    task->expected = inv;
    return 1;
}

int mp_guestprotect_fetch(void *ctx, uint64_t addr, uint8_t *p, size_t n) {
    mp_guestprotect *t = ctx;
    return t && mp_image_fetch(t->image, addr, p, n);
}

int mp_guestprotect_read(void *ctx, uint64_t addr, uint8_t *p, size_t n) {
    mp_guestprotect *t = ctx;
    return t && mp_image_read(t->image, addr, p, n);
}

int mp_guestprotect_write(void *ctx, uint64_t addr, uint8_t *p, size_t n) {
    mp_guestprotect *t = ctx;
    if (!t || !t->image || !t->cpu || !n || !p || n-1 > UINT64_MAX-addr) return 0;
    mp_image *im = t->image;
    if (t->seal_pc) return mp_image_write(im, addr, p, n);
    if (im->sealed || !im->file || t->expected.count > MP_CHAIN_SLOTS) return 0;
    for (size_t i = 0; i < t->expected.count; ++i) {
        const mp_chain_slot *fix = &t->expected.slots[i];
        const uint64_t slot = im->base + fix->slot_offset;
        if (addr < slot ? slot-addr >= n : addr-slot >= 8) continue;
        uint8_t insn[4];
        if (addr != slot || n != 8 || t->store_pc[i] ||
            word(p) != im->base + fix->target_offset ||
            !mp_image_fetch(im, t->cpu->pc, insn, 4) ||
            !mp_image_write(im, addr, p, n)) return 0;
        t->store_pc[i] = t->cpu->pc;
        return 1;
    }
    /* No extra pointer, padding or guard writes in __const. */
    return addr >= im->data_addr && addr-im->data_addr < im->data_size &&
           mp_image_write(im, addr, p, n);
}

mp_darwin_result mp_guestprotect_handle(mp_guestprotect *t, mp_cpu_stop stop,
                                        mp_darwin_trap *trap) {
    if (!t || !t->image || !t->image->file || !t->image->bootstrap ||
        t->image->sealed || t->seal_pc || !t->expected.count ||
        t->expected.count > MP_CHAIN_SLOTS ||
        !mp_darwin_decode(t->cpu, stop, mp_guestprotect_fetch, t, trap))
        return MP_DARWIN_INVALID;

    mp_cpu *cpu = t->cpu;
    mp_image *im = t->image;
    const mp_image_segment *s = &im->segments[1];
    if (trap->raw_x16 != GUEST_MPROTECT || cpu->x[0] != s->vmaddr ||
        cpu->x[1] != s->vmsize || cpu->x[2] != GUEST_PROT_READ)
        return MP_DARWIN_UNSUPPORTED;
    /* Check both guest write provenance and final values before changing a
     * permission. Neither host-patched words nor a prefix count as success. */
    for (size_t i = 0; i < t->expected.count; ++i) {
        const mp_chain_slot *fix = &t->expected.slots[i];
        uint8_t raw[8];
        if (!t->store_pc[i] || !mp_image_read(im, im->base+fix->slot_offset, raw, 8) ||
            word(raw) != im->base+fix->target_offset) return MP_DARWIN_UNSUPPORTED;
    }
    mp_image_seal(im);
    t->seal_pc = trap->pc;
    cpu->x[0] = cpu->x[1] = 0;
    cpu->nzcv &= ~UINT32_C(0x20000000);
    return MP_DARWIN_RESUME;
}
