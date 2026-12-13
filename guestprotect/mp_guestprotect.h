#ifndef MACPAD_MP_GUESTPROTECT_H
#define MACPAD_MP_GUESTPROTECT_H

#include "../darwinabi/mp_darwin.h"
#include "../image/mp_chain_inventory.h"

#ifdef __cplusplus
extern "C" {
#endif

/* One serialized bootstrap task. The borrowed image, its immutable file and
 * the CPU must stay alive and at stable addresses until the task is dropped.
 * Initialize immediately after opening, before running any guest instruction.
 * Discard this record on teardown/replacement, including same-base remaps.
 * Never edit the record or guest memory outside the interpreter callbacks. */
typedef struct {
    mp_image *image;
    mp_cpu *cpu;
    mp_chain_inventory expected;
    uint64_t store_pc[MP_CHAIN_SLOTS]; /* Zero until the exact guest write. */
    uint64_t seal_pc; /* Zero until the one accepted guest request. */
} mp_guestprotect;

int mp_guestprotect_init(mp_guestprotect *task, mp_image *image, mp_cpu *cpu);

/* Use for every mapped interpreter access to this loader. Only exact
 * inventory writes are allowed in __const before sealing. Ordinary __data
 * remains writable; no write can overlap a pending fixup partially. */
int mp_guestprotect_fetch(void *task, uint64_t address, uint8_t *bytes, size_t length);
int mp_guestprotect_read(void *task, uint64_t address, uint8_t *bytes, size_t length);
int mp_guestprotect_write(void *task, uint64_t address, uint8_t *bytes, size_t length);

/* Pass a real MP_CPU_SVC stop exactly once. RESUME accepts only a complete
 * __DATA_CONST read-only request after verified stores. INVALID changes
 * nothing; UNSUPPORTED only fills trap. Stop on both, never forward. */
mp_darwin_result mp_guestprotect_handle(mp_guestprotect *task, mp_cpu_stop stop,
                                        mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
