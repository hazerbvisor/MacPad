#ifndef MP_TEST_GUEST_IA_H
#define MP_TEST_GUEST_IA_H

#include "cpu/mp_cpu.h"
#include "reloc12/mp_reloc12.h"

/* Test-only policy overlay. NOT an image verifier or an execution grant.
 * A trusted test owns the CPU, independently pinned code and IA manifest,
 * exact original encoded data, and ordinary authorized guest memory callbacks.
 * One serialized owner, no aliases or out-of-band mutation. A successful
 * write must update live[] synchronously. None of these buffers may move. */
typedef struct {
    mp_reloc12_input raw;          /* one format-12 IA section */
    const mp_reloc12_plan *expected;
    MPGuestAuth guest_key;
    const uint8_t *text, *live;    /* approved code, private data aperture */
    size_t text_size, live_size;
    mp_cpu_access fetch, read, write;
    void *context;
} mp_ia_spec;

typedef struct {
    uint64_t slot, target, raw, signed_value;
    uint16_t diversity;
    uint8_t phase;
} mp_ia_slot;

typedef struct {
    uint8_t stage, index;
} mp_ia_origin;

typedef struct {
    mp_ia_spec map;
    mp_cpu *cpu;
    uint64_t next_pc;
    size_t count, signs, stores, branches;
    mp_ia_slot slots[MP_R12_SLOTS];
    mp_ia_origin origin[31];
    unsigned window, state, authenticated_entry;
} mp_ia_gate;

/* Begin with unpublished data. A failed begin invalidates the gate except on
 * invalid aliasing. Never reuse or inspect a failed gate. */
int mp_ia_begin(mp_ia_gate *gate, mp_cpu *cpu, const mp_ia_spec *spec);

/* Single-step the existing interpreter. Stop permanently on any fault,
 * unsupported operation or fixture exit. SVC suspends; only the trusted
 * owner can accept the external protection transaction below. */
mp_cpu_stop mp_ia_step(mp_ia_gate *gate);

/* Authority remains outside this adapter. Call ONLY after a validated guest
 * request and successful one-way guest protection update. This function
 * rechecks the signed slots, freezes their writes and permits fresh reloads.
 * It neither changes host protections nor emulates an arbitrary syscall. */
int mp_ia_after_protection(mp_ia_gate *gate);

#endif
