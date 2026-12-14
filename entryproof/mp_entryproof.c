#include "mp_entryproof7.h"
#include "../bootloader/mp_bootloader_internal.h"
#include "../guestargs/mp_entry.h"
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

static mp_cpu initial_cpu(uint64_t pc, uint64_t sp) {
    /* Distinct sentinels ensure a no-op or unrelated write cannot pass. */
    mp_cpu cpu = {.pc = pc, .sp = sp, .nzcv = UINT32_C(0xb0000000),
                  .tpidr_el0 = UINT64_C(0x7ffd0000), .tpidrro_el0 = UINT64_C(0x7ffe0000)};
    cpu.x[0] = ~sp;
    for (unsigned i = 1; i < 31; ++i) cpu.x[i] = UINT64_C(0xabc0000000000000) + i;
    return cpu;
}

/* Not an admission route. Both one-word gates must first validate a plan
   and bind this word to an independent identity. Never expose a raw runner. */
static mp_entryproof_status retire(one_word *source, uint64_t offset, uint64_t guest_sp,
                                   mp_entryproof_result *out) {
    /* Allow only A64 ADD X0, SP, #0. This pattern is a predicate, NEVER
       the source for fetch. Do not skip or reinterpret PAC, BTI or a trap. */
    static const uint8_t handoff[4] = {0xe0, 0x03, 0x00, 0x91};
    if (memcmp(source->word, handoff, sizeof handoff)) return MP_ENTRYPROOF_WORD;

    mp_cpu cpu = initial_cpu(source->pc, guest_sp);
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
enum { PAGE7 = 16384, THREAD7_BYTES = 68 * 4 };
typedef struct {
    const mp_entryproof7_pin *pin;
    const mp_entryproof7_layout *layout;
    uint64_t pc, file_entry, text_offset, text_size, file_state;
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

/* Fresh inventory of the authorized immutable wrapper, never a report
 * provided by an app, CLI or caller. This shares only the structural
 * metadata policy with the read-only inspector. */
_Static_assert((int)MP_BL7_MAX_BYTES == (int)MP_BOOTPLAN_BYTES, "entry size cap mismatch");

static int profile7(const mp_bl_slice *s, const uint8_t *wrapper, void *context) {
    location7 *location = context;
    const mp_entryproof7_pin *pin = location->pin;
    const mp_entryproof7_layout *layout = location->layout;
    if (!wrapper || s->entry7_status != MP_BL7_METADATA_ONLY ||
        memcmp(s->uuid, pin->uuid, 16) || s->slice_offset != pin->slice_offset ||
        s->slice_size != pin->slice_size || s->entry_offset != pin->entry_offset) return 0;
    const mp_bl_segment *link = &s->segments[6];
    /* The profiler checked endpoint arithmetic and contiguous segments. */
    const uint64_t span = link->vmaddr + link->vmsize;
    if (span > MP_BOOTPLAN_BYTES || !layout7(layout, span)) return 0;
    location->pc = layout->slide + s->pc;
    location->file_entry = s->slice_offset + s->entry_offset;
    location->text_offset = s->text_offset;
    location->text_size = s->text_size;
    if (s->thread_state64_offset >= 32 + 16 && s->thread_state64_offset <= s->header_size &&
        THREAD7_BYTES <= s->header_size - s->thread_state64_offset)
        location->file_state = s->slice_offset + s->thread_state64_offset;
    return 1;
}

static int locate7(const uint8_t *wrapper, size_t length, location7 *location) {
    /* The same inventory must pass the profile filter and slot census.
     * The filter runs before the census reads any slot, not after it. */
    mp_bl_chain_counts counts;
    return mp_bl_count_arm64e_if(wrapper, length, &counts, profile7, location) &&
           counts.pages == 5 && location->pc && location->file_entry &&
           location->file_entry <= length && length - location->file_entry >= 4;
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
    location7 location = {.pin = pin, .layout = layout};
    if (!locate7(wrapper, length, &location)) return MP_ENTRYPROOF_PLAN;

    /* Only here can a word become guest code. FAT offset applies once to
     * the byte read, never to the guest PC. A slide applies only to PC. */
    one_word source = {.pc = location.pc};
    memcpy(source.word, wrapper + (size_t)location.file_entry, sizeof source.word);
    return retire(&source, pin->entry_offset, layout->sp, out);
}

/* All offsets are relative to the one checked ARM64e slice. The profile
 * requires matching file and VM displacements in the RX __text section. */
static int in_text7(const location7 *loc, uint64_t off, uint64_t size) {
    return off >= loc->text_offset && size <= loc->text_size &&
           off - loc->text_offset <= loc->text_size - size;
}

enum { START_BYTES = 20 };

static int startup_words(const uint8_t bytes[START_BYTES], uint64_t entry, uint64_t target) {
    /* Predicates only. Never synthesize, rewrite or skip guest instructions.
     * Apple dyldStartup.s, ARM64: capture SP, align SP, clear FP/LR, B start. */
    static const uint8_t prefix[16] = {
        0xe0, 0x03, 0x00, 0x91, 0x1f, 0xec, 0x7c, 0x92,
        0x1d, 0x00, 0x80, 0xd2, 0x1e, 0x00, 0x80, 0xd2
    };
    if (memcmp(bytes, prefix, sizeof prefix)) return 0;
    /* The branch PC, not its return address, is the displacement origin.
     * Both offsets are already bounded by MP_BOOTPLAN_BYTES (64 MiB). */
    const int64_t delta = (int64_t)target - (int64_t)entry - 16;
    const uint32_t branch = 0x14000000u | ((uint32_t)(delta / 4) & 0x03ffffffu);
    for (unsigned i = 0; i < 4; ++i)
        if (bytes[16 + i] != (uint8_t)(branch >> (i * 8))) return 0;
    return 1;
}

/* Only for the separately authorized five-word check. XNU takes the
 * dynamic linker's thread state, replaces PC with the slid entry and
 * installs SP after constructing the initial frame. A guest value is
 * just an integer here, never a host pointer or a pre-authorized target. */
static int thread7(const uint8_t *state, uint64_t pc, uint64_t sp, mp_cpu *out) {
    /* This profile does not interpret opaque pointer-state flags. */
    if (state[268] || state[269] || state[270] || state[271]) return 0;
    mp_cpu cpu = {.pc = pc, .sp = sp, .nzcv = (uint32_t)(state[267] & 0xf0u) << 24};
    /* X0..X28, FP and LR; never the file SP or an unslid PC. */
    for (unsigned i = 0; i < 31; ++i)
        for (unsigned j = 0; j < 8; ++j)
            cpu.x[i] |= (uint64_t)state[8 * i + j] << (8 * j);
    *out = cpu;
    return 1;
}

/* Check the preserved arguments directly against the original bytes, not
 * just another copy of the interpreter's initial register bank. */
static int arguments7(const uint8_t *state, const mp_cpu *cpu) {
    for (unsigned at = 8; at < 29 * 8; ++at)
        if (state[at] != (uint8_t)(cpu->x[at / 8] >> (8 * (at % 8)))) return 0;
    return (cpu->nzcv >> 24) == (state[267] & 0xf0u);
}

mp_entryproof_status mp_entryproof7_check_start(
    const uint8_t *wrapper, size_t length, const mp_entryproof7_start_pin *pin,
    const mp_entryproof7_layout *layout, const uint8_t *stack, size_t stack_size,
    mp_entryproof7_authorize_start authorize, void *context, mp_entryproof_result *out) {
    if (!out) return MP_ENTRYPROOF_DENIED;
    *out = (mp_entryproof_result){0};
    if (!wrapper || !layout || !stack || !pin || !authorize ||
        stack_size != layout->stack_size || !stack_size || stack_size > MP_STARTUP_MAX_STACK ||
        !identity7(&pin->image, length) || !pin->start_offset || (pin->start_offset & 3) ||
        pin->start_offset > pin->image.slice_size - 4 ||
        authorize(context, wrapper, length, pin, layout, stack, stack_size) != 1)
        return MP_ENTRYPROOF_DENIED;

    location7 loc = {.pin = &pin->image, .layout = layout};
    const uint64_t entry = pin->image.entry_offset, target = pin->start_offset;
    mp_entry_t frame;
    if (!locate7(wrapper, length, &loc) || length - loc.file_entry < START_BYTES ||
        !loc.file_state || loc.file_state > length || length - loc.file_state < THREAD7_BYTES ||
        !in_text7(&loc, entry, START_BYTES) || !in_text7(&loc, target, 4) ||
        (target >= entry && target < entry + START_BYTES) ||
        !mp_entry_decode_kernel(stack, stack_size, layout->stack_start, layout->sp,
                                layout->app_start, &frame))
        return MP_ENTRYPROOF_PLAN;

    const uint8_t *state = wrapper + (size_t)loc.file_state;
    mp_cpu cpu;
    if (!thread7(state, loc.pc, frame.args.sp, &cpu)) return MP_ENTRYPROOF_PLAN;
    uint8_t bytes[START_BYTES];
    memcpy(bytes, wrapper + (size_t)loc.file_entry, sizeof bytes);
    if (!startup_words(bytes, entry, target)) return MP_ENTRYPROOF_WORD;

    /* Use a fresh one-word fetch window at each step. No data accesses or
     * speculative fetches. Even a correct branch cannot expose a sixth word. */
    mp_cpu expected = cpu;
    for (unsigned i = 0; i < 5; ++i) {
        one_word source = {.pc = expected.pc};
        memcpy(source.word, bytes + 4 * i, sizeof source.word);
        switch (i) {
            case 0: expected.x[0] = frame.args.sp; break;
            case 1: expected.sp &= ~UINT64_C(15); break;
            case 2: expected.x[29] = 0; break;
            case 3: expected.x[30] = 0; break;
        }
        expected.pc = i == 4 ? layout->slide + target : expected.pc + 4;
        if (mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, &source) != MP_CPU_LIMIT ||
            source.fetches != 1 || cpu.pc != expected.pc || cpu.sp != expected.sp ||
            cpu.nzcv != expected.nzcv || cpu.tpidr_el0 != expected.tpidr_el0 ||
            cpu.tpidrro_el0 != expected.tpidrro_el0 || memcmp(cpu.x, expected.x, sizeof cpu.x))
            return MP_ENTRYPROOF_STATE;
    }
    if (!arguments7(state, &cpu)) return MP_ENTRYPROOF_STATE;
    *out = (mp_entryproof_result){entry, target};
    return MP_ENTRYPROOF_RETIRED;
}
