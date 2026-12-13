#include "mp_entryproof.h"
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

/* Not an admission route. The caller below must first validate the plan and
   bind this one word to an independent identity. Never expose a raw runner. */
static mp_entryproof_status retire(one_word *source, uint64_t offset, uint64_t guest_sp,
                                   mp_entryproof_result *out) {
    /* Allow only A64 ADD X0, SP, #0. This pattern is a predicate, NEVER
       the source for fetch. Do not skip or reinterpret PAC, BTI or a trap. */
    static const uint8_t handoff[4] = {0xe0, 0x03, 0x00, 0x91};
    if (memcmp(source->word, handoff, sizeof handoff)) return MP_ENTRYPROOF_WORD;

    /* Distinct sentinels ensure a no-op or unrelated write cannot pass. */
    mp_cpu cpu = {.pc = source->pc, .sp = guest_sp, .nzcv = UINT32_C(0xb0000000),
                  .tpidr_el0 = UINT64_C(0x7ffd0000)};
    cpu.x[0] = ~guest_sp;
    for (unsigned i = 1; i < 31; ++i) cpu.x[i] = UINT64_C(0xabc0000000000000) + i;
    const mp_cpu before = cpu;
    if (mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, source) != MP_CPU_LIMIT ||
        source->fetches != 1 || cpu.pc != before.pc + 4 || cpu.x[0] != before.sp ||
        cpu.sp != before.sp || cpu.nzcv != before.nzcv || cpu.tpidr_el0 != before.tpidr_el0 ||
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
