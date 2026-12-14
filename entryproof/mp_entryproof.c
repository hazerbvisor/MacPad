#include "mp_entryproof7.h"
#include "../bootloader/mp_bootloader_internal.h"
#include "../startup/mp_startup.h"
#include "../cpu/mp_cpu.h"

#include <string.h>

typedef struct {
    uint64_t pc;
    uint8_t word[4];
    unsigned fetches;
} one_word;

static int fetch(void *context, uint64_t pc, uint8_t *bytes, size_t size) {
    one_word *source = context;
    if (++source->fetches != 1 || pc != source->pc || size != sizeof source->word)
        return 0;
    memcpy(bytes, source->word, size);
    return 1;
}

/* Not an admission route. Both gates below must first validate a plan and
   bind this one word to an independent identity. Never expose a raw runner. */
static mp_entryproof_status retire(one_word *source, uint64_t offset, uint64_t guest_sp,
                                   mp_entryproof_result *out) {
    /* Allow only A64 ADD X0, SP, #0. This pattern is a predicate, NEVER
       the source for fetch. Do not skip or reinterpret PAC, BTI or a trap. */
    static const uint8_t handoff[4] = {0xe0, 0x03, 0x00, 0x91};
    if (memcmp(source->word, handoff, sizeof handoff)) return MP_ENTRYPROOF_WORD;

    /* Distinct sentinels ensure a no-op or unrelated write cannot pass. */
    mp_cpu cpu = {.pc = source->pc, .sp = guest_sp, .nzcv = UINT32_C(0xb0000000),
                  .tpidr_el0 = UINT64_C(0x7ffd0000), .tpidrro_el0 = UINT64_C(0x7ffe0000)};
    cpu.x[0] = ~guest_sp;
    for (unsigned i = 1; i < 31; ++i) cpu.x[i] = UINT64_C(0xabc0000000000000) + i;
    const mp_cpu before = cpu;
    if (mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, source) != MP_CPU_LIMIT ||
        source->fetches != 1 || cpu.pc != before.pc + 4 || cpu.x[0] != before.sp ||
        cpu.sp != before.sp || cpu.nzcv != before.nzcv || cpu.tpidr_el0 != before.tpidr_el0 ||
        cpu.tpidrro_el0 != before.tpidrro_el0 ||
        memcmp(cpu.x + 1, before.x + 1, sizeof cpu.x - sizeof cpu.x[0]))
        return MP_ENTRYPROOF_STATE;

    *out = (mp_entryproof_result){offset, offset + 4};
    return MP_ENTRYPROOF_RETIRED;
}

mp_entryproof_status mp_entryproof_check(const mp_bootplan_pin *pin,
                                         const mp_bootplan_image *image,
                                         uint64_t slide, uint64_t guest_sp,
                                         mp_entryproof_issue issue,
                                         void *context, mp_entryproof_result *out) {
    if (!out) return MP_ENTRYPROOF_DENIED;
    *out = (mp_entryproof_result){0};
    if (!issue || !slide || !guest_sp || (guest_sp & 7)) return MP_ENTRYPROOF_DENIED;

    mp_bootplan plan;
    if (mp_bootplan_check(pin, image, slide, &plan) != MP_BOOTPLAN_OK ||
        !mp_bootplan_can_fetch(&plan, plan.entry))
        return MP_ENTRYPROOF_PLAN;

    /* bootplan requires fileoff=0 for the first RX segment and matching
       displacements for its regular code section. No FAT offset is included. */
    const uint64_t offset = plan.entry - plan.segments[0].vmaddr;
    one_word source = {.pc = plan.entry};
    if (issue(context, pin, image, offset, source.word) != 1)
        return MP_ENTRYPROOF_DENIED;
    return retire(&source, offset, guest_sp, out);
}

/* No masking the subtype or relaxing the plain-ARM64 plan, bootstrap
 * mapper or guest runtime. This second gate still issues only one word. */
enum { PAGE7 = 16384 };
typedef struct {
    const mp_entryproof7_pin *pin;
    const mp_entryproof7_layout *layout;
    uint64_t pc, file_entry;
} location7;

static int identity7(const mp_entryproof7_pin *pin, size_t length) {
    const uint8_t zero[32] = {0};
    return pin && length && length <= MP_BOOTPLAN_BYTES && pin->file_size == length &&
           memcmp(pin->evidence_sha256, zero, 32) && memcmp(pin->uuid, zero, 16) &&
           memcmp(pin->cache_uuid, zero, 16) && memcmp(pin->uuid, pin->cache_uuid, 16) &&
           !(pin->slice_offset % PAGE7) && pin->slice_offset <= length &&
           pin->slice_size <= length - pin->slice_offset && pin->slice_size >= 4 &&
           pin->entry_offset && !(pin->entry_offset % 4) &&
           pin->entry_offset <= pin->slice_size - 4;
}

/* These reservations are the entire virtual topology of this proof.
 * Nothing is mapped. Reject collisions even in zero-fill tails and cache gaps. */
static int layout7(const mp_entryproof7_layout *l, uint64_t image_size) {
    const uint64_t ceiling = UINT64_C(1) << 48;
    const struct { uint64_t base, size; } ranges[] = {
        {l->slide, image_size}, {l->app_start, l->app_size},
        {l->cache_start, l->cache_size}, {l->stack_start, l->stack_size}
    };
    for (unsigned i = 0; i < 4; ++i) {
        const uint64_t base = ranges[i].base, n = ranges[i].size;
        if (!base || !n || (base | n) % PAGE7 || base >= ceiling || n > ceiling - base)
            return 0;
        for (unsigned j = 0; j < i; ++j)
            if (base < ranges[j].base + ranges[j].size && ranges[j].base < base + n)
                return 0;
    }
    /* Room for a minimally nonempty vector frame and one-character argv[0].
     * This proves a numeric SP only, not the contents of the initial stack. */
    return l->stack_size <= MP_STARTUP_MAX_STACK && !(l->sp & 7) &&
           l->sp >= l->stack_start + MP_STARTUP_HEADROOM &&
           l->sp <= l->stack_start + l->stack_size - (6 * 8 + 2);
}

static uint32_t little32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t little64(const uint8_t *p) {
    return little32(p) | (uint64_t)little32(p + 4) << 32;
}

/* The profiler checked command extents, seven ordered segments, permissions,
 * disjoint VM and file spans, RX entry and auxiliary table ranges. Require
 * the observed section shape and check every section, not just __text. */
static int sections7(const mp_bl_slice *s, const uint8_t *slice) {
    static const uint32_t expected[] = {5, 1, 2, 4, 4, 2, 0};
    static const uint32_t attributes[7][5] = {
        {0x80000400u, 0, 2, 0, 0}, {0}, {0}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0}, {0}
    };
    static const char text[16] = "__text";
    if (little32(slice + 16) != 20) return 0;
    unsigned i = 0;
    for (size_t pos = 32; pos < s->header_size;) {
        if (s->header_size - pos < 8) return 0;
        const uint8_t *cmd = slice + pos;
        const uint32_t kind = little32(cmd), size = little32(cmd + 4);
        if (size < 8 || size % 8 || size > s->header_size - pos) return 0;
        pos += size;
        if ((kind == 5 && size != 288) || (kind == 15 && size != 32) ||
            (kind == 0x32 && size != 32)) return 0;
        if (kind != 0x19) continue;
        if (i >= 7) return 0;
        const mp_bl_segment *seg = &s->segments[i];
        if (seg->sections != expected[i] || size != 72 + 80 * seg->sections) return 0;
        uint64_t end = i ? seg->vmaddr : s->header_size;
        for (unsigned j = 0; j < seg->sections; ++j) {
            const uint8_t *p = cmd + 72 + 80 * j;
            const uint64_t addr = little64(p + 32), n = little64(p + 40);
            const uint32_t off = little32(p + 48), align = little32(p + 52);
            if (memcmp(p + 16, cmd + 8, 16) || !n || addr < end ||
                addr > seg->vmaddr + seg->vmsize || n > seg->vmaddr + seg->vmsize - addr ||
                align > 31 || addr % (UINT64_C(1) << align) ||
                seg->attributes[j] != attributes[i][j] ||
                little32(p + 56) || little32(p + 60)) return 0;
            if (attributes[i][j] == 1 ? off != 0 : off != addr) return 0;
            if (!i && !j && memcmp(p, text, sizeof text)) return 0;
            end = addr + n;
        }
        ++i;
    }
    return i == 7;
}

static int profile7(const mp_bl_slice *s, const uint8_t *wrapper, void *context) {
    location7 *location = context;
    const mp_entryproof7_pin *pin = location->pin;
    const mp_entryproof7_layout *layout = location->layout;
    static const uint32_t aux[] = {0x80000033u, 2, 0xb, 0x2a, 0x1e, 0x26, 0x29, 0x1d};
    const uint32_t blockers = MP_BL_UNPINNED | MP_BL_ARM64E | MP_BL_LAYOUT |
        MP_BL_COMMANDS | MP_BL_CHAINS | MP_BL_FLAGS | (pin->slice_offset ? MP_BL_FAT : 0);
    if (s->blockers != blockers || s->arm64e_issues || s->arm64e_starts != 5 ||
        s->raw_subtype != 0x80000002u || s->flags != 0x85 || s->filetype != 7 ||
        s->platform != 1 || !s->minos || s->sdk < s->minos ||
        s->segment_count != 7 || s->header_size != 2568 ||
        s->extra_commands != 8 || memcmp(s->extra_ids, aux, sizeof aux) ||
        !s->has_fixups || s->imports || s->fixups_size != 176 ||
        !s->has_uuid || memcmp(s->uuid, pin->uuid, 16) ||
        s->slice_offset != pin->slice_offset || s->slice_size != pin->slice_size ||
        !s->has_entry || !s->entry_in_text || s->entry_offset != pin->entry_offset ||
        s->base || s->pc != s->entry_offset) return 0;
    const mp_bl_segment *link = &s->segments[6];
    /* The profiler checked endpoint arithmetic and contiguous segments. */
    const uint64_t span = link->vmaddr + link->vmsize;
    if (span > MP_BOOTPLAN_BYTES || !layout7(layout, span) ||
        !sections7(s, wrapper + (size_t)s->slice_offset)) return 0;
    location->pc = layout->slide + s->pc;
    location->file_entry = s->slice_offset + s->entry_offset;
    return 1;
}

mp_entryproof_status mp_entryproof7_check(const uint8_t *wrapper, size_t length,
                                          const mp_entryproof7_pin *pin,
                                          const mp_entryproof7_layout *layout,
                                          mp_entryproof7_authorize authorize,
                                          void *context, mp_entryproof_result *out) {
    if (!out) return MP_ENTRYPROOF_DENIED;
    *out = (mp_entryproof_result){0};
    if (!wrapper || !layout || !authorize || !identity7(pin, length) ||
        authorize(context, wrapper, length, pin, layout) != 1) return MP_ENTRYPROOF_DENIED;
    /* The same inventory must pass the profile filter and slot census.
     * The filter runs before the census reads any slot, not after it. */
    location7 location = {.pin = pin, .layout = layout};
    mp_bl_chain_counts counts;
    if (!mp_bl_count_arm64e_if(wrapper, length, &counts, profile7, &location) ||
        counts.pages != 5 || !location.pc || !location.file_entry ||
        location.file_entry > length || length - location.file_entry < 4)
        return MP_ENTRYPROOF_PLAN;

    /* Only here can a word become guest code. FAT offset applies once to
     * the byte read, never to the guest PC. A slide applies only to PC. */
    one_word source = {.pc = location.pc};
    memcpy(source.word, wrapper + (size_t)location.file_entry, sizeof source.word);
    return retire(&source, pin->entry_offset, layout->sp, out);
}
