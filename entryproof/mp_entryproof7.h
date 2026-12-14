#ifndef MACPAD_ENTRYPROOF7_H
#define MACPAD_ENTRYPROOF7_H

#include "mp_entryproof.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Independent expectations, not observations supplied by a guest. The
 * evidence digest covers build, wrapper, selected slice, and the ordered
 * cache set (including member content hashes). See tools/identity7. */
typedef struct {
    uint8_t evidence_sha256[32], uuid[16], cache_uuid[16];
    uint64_t file_size, slice_offset, slice_size, entry_offset;
} mp_entryproof7_pin;

/* Guest-only numeric reservations. The stack pointer must be inside its
 * reservation. No host addresses, memory callbacks or executable mappings. */
typedef struct {
    uint64_t slide, app_start, app_size, cache_start, cache_size;
    uint64_t stack_start, stack_size, sp;
} mp_entryproof7_layout;

/* A required trusted local authority, never supplied by the guest. Return
 * EXACTLY 1 only after independent authorization of this operation, verification
 * of the whole immutable wrapper and selected slice, confirmation of the build
 * and complete matching cache set against the independent evidence pin, and
 * validation of the guest reservations against it. Do not reopen paths or
 * derive a permission from an observation. This callback cannot issue a word.
 * No default authorizer exists. */
typedef int (*mp_entryproof7_authorize)(void *context, const uint8_t *wrapper,
                                        size_t length, const mp_entryproof7_pin *pin,
                                        const mp_entryproof7_layout *layout);

/* One isolated, unchanged SP-to-X0 instruction at a checked ARM64e entry,
 * never image admission, continuation, or a JIT. All inputs MUST be immutable
 * and alive for the full call. out must be separate. Only RETIRED succeeds;
 * all failures clear the output. */
mp_entryproof_status mp_entryproof7_check(const uint8_t *wrapper, size_t length,
                                          const mp_entryproof7_pin *pin,
                                          const mp_entryproof7_layout *layout,
                                          mp_entryproof7_authorize authorize,
                                          void *context, mp_entryproof_result *out);

/* Separate opt-in proof of the ARM64 dyld assembly-to-C transition.
 * start_offset is an independently expected slice-relative branch target;
 * do not derive it from the candidate. The authority MUST verify that pin
 * in addition to all checks for the one-word proof, authorize the full
 * five-instruction operation, verify the expected main image header and
 * authorize this same immutable stack snapshot. The app reservation starts
 * at its header. No default authority, Files route or continuation exists. */
typedef struct {
    mp_entryproof7_pin image;
    uint64_t start_offset;
} mp_entryproof7_start_pin;

typedef int (*mp_entryproof7_authorize_start)(
    void *context, const uint8_t *wrapper, size_t length,
    const mp_entryproof7_start_pin *pin, const mp_entryproof7_layout *layout,
    const uint8_t *stack, size_t stack_size);

/* Same lifetime and output rules as above. Validate the initial stack, then
 * use the same authorized slice's integer thread state and NZCV, and
 * retire just the five approved words. On success next_offset identifies
 * the branch destination; no instruction at that destination was fetched. */
mp_entryproof_status mp_entryproof7_check_start(
    const uint8_t *wrapper, size_t length, const mp_entryproof7_start_pin *pin,
    const mp_entryproof7_layout *layout, const uint8_t *stack, size_t stack_size,
    mp_entryproof7_authorize_start authorize, void *context, mp_entryproof_result *out);

#ifdef __cplusplus
}
#endif
#endif
