#ifndef MACPAD_MP_STARTUP_H
#define MACPAD_MP_STARTUP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixture policy, not Darwin limits. String capacity includes the final NUL. */
#define MP_STARTUP_MAX_STACK 65536u
#define MP_STARTUP_HEADROOM 256u
#define MP_STARTUP_MAX_VECTOR 32u
#define MP_STARTUP_MAX_STRING 256u

typedef struct {
    uint64_t sp;                   /* Initial aligned KernelArgs-like frame. */
    uint64_t argc, argv, envp, apple; /* LC_MAIN argument values, in order. */
} mp_startup_t;

/* Build an ARM64 fixture frame in a private host buffer representing the
 * guest range [base, base + size). base is 16-byte aligned, mach_header is
 * the guest address of the executable header. Both must be nonzero.
 * argv must name a program. NULL envp or apple means an empty vector.
 * The input vectors are trusted host data: each must be readable through
 * its NULL sentinel or MAX_VECTOR+1 slots, and each string through its
 * terminator or MAX_STRING bytes. No inputs may change during the call.
 * stack and out must be valid, non-overlapping output buffers. No guest
 * address is dereferenced by the host. Success (1) replaces the stack
 * with a zero-filled stack plus the initial frame. Failure (0) changes
 * neither output. The caller must check the actual guest mappings. */
int mp_startup_build(uint8_t *stack, size_t size, uint64_t base,
                     uint64_t mach_header, const char *const argv[],
                     const char *const envp[], const char *const apple[],
                     mp_startup_t *out);

#ifdef __cplusplus
}
#endif
#endif
