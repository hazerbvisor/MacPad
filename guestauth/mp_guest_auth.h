#ifndef MP_GUEST_AUTH_H
#define MP_GUEST_AUTH_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An explicit IA key for the synthetic guest only. Not host pointers, keys,
 * capabilities, or authorization to run external images. Zero = unconfigured. */
typedef struct {
    uint64_t key_hi;
    uint64_t key_lo;
} MPGuestAuth;

/* This fixture profile takes independent checked guest VAs, before any
 * signature is added. TBI off, lower 48-bit range, IA only, address diversity.
 * Returns 1 on success, 0 without writing result on any error. */
int mp_guest_auth_sign(const MPGuestAuth *ctx, uint64_t target, uint64_t slot,
                       uint16_t diversity, uint8_t key, uint8_t addr_div,
                       uint64_t *result);

/* Compare the complete word to a signature of the independently known target.
 * No unauthenticated address is returned, even on error. */
int mp_guest_auth_verify(const MPGuestAuth *ctx, uint64_t signed_value,
                         uint64_t target, uint64_t slot, uint16_t diversity,
                         uint8_t key, uint8_t addr_div);

#ifdef __cplusplus
}
#endif

#endif
