#ifndef MACPAD_ENTRYPROOF_H
#define MACPAD_ENTRYPROOF_H

#include "../bootplan/mp_bootplan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MP_ENTRYPROOF_DENIED = 0, MP_ENTRYPROOF_PLAN, MP_ENTRYPROOF_WORD,
    MP_ENTRYPROOF_STATE, MP_ENTRYPROOF_RETIRED
} mp_entryproof_status;

typedef struct {
    uint64_t entry_offset, next_offset; /* Relative to the loader, not host PCs. */
} mp_entryproof_result;

/* Trust boundary, not a generic read callback. Supply only from the owner of
 * an authorized, immutable slice. It MUST verify the independent manifest,
 * cache, digest, and all normalized metadata against that same slice, then
 * return exactly 1 with the four unchanged bytes at the slice-relative offset.
 * Never grant this based on an inspection report or UUID alone. No default
 * issuer exists. Inputs must remain stable, and output must not alias them. */
typedef int (*mp_entryproof_issue)(void *context, const mp_bootplan_pin *pin,
                                   const mp_bootplan_image *image,
                                   uint64_t offset, uint8_t word[4]);

/* One isolated stack-pointer handoff only. Nonzero slide and guest SP.
 * No guest memory, host path, JIT, continuation, or loader admission.
 * Only MP_ENTRYPROOF_RETIRED denotes success. Every failure clears out. */
mp_entryproof_status mp_entryproof_check(const mp_bootplan_pin *pin,
                                         const mp_bootplan_image *image,
                                         uint64_t slide, uint64_t guest_sp,
                                         mp_entryproof_issue issue,
                                         void *context, mp_entryproof_result *out);

#ifdef __cplusplus
}
#endif
#endif
