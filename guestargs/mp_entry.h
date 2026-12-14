#ifndef MACPAD_MP_ENTRY_H
#define MACPAD_MP_ENTRY_H

#include "../startup/mp_startup.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A guest virtual address and a byte count excluding the checked final NUL. */
typedef struct {
    uint64_t address;
    size_t length;
} mp_entry_string_t;

typedef struct {
    mp_startup_t args;  /* SP and the argument values for a later C entry. */
    size_t envc, applec;
    mp_entry_string_t argv[MP_STARTUP_MAX_VECTOR];
    mp_entry_string_t envp[MP_STARTUP_MAX_VECTOR];
    mp_entry_string_t apple[MP_STARTUP_MAX_VECTOR];
} mp_entry_t;

/* Decode a stable guest stack snapshot, not host pointers. expected_header
 * must be independently obtained from the mapped main image. The snapshot
 * and output must be separate buffers; no partial output on rejection.
 * This checks the shape of a dynamic first-loader frame, not its contents
 * against an application policy or a Mach-O executable mapping. */
int mp_entry_decode(const uint8_t *stack, size_t size, uint64_t base,
                    uint64_t sp, uint64_t expected_header, mp_entry_t *out);

/* For the initial dyld KernelArgs pointer only. Accept word alignment before
 * the guest saves the original SP and aligns its working stack. All other
 * checks are identical. Existing callers keep their 16-byte entry contract. */
int mp_entry_decode_kernel(const uint8_t *stack, size_t size, uint64_t base,
                           uint64_t sp, uint64_t expected_header, mp_entry_t *out);

#ifdef __cplusplus
}
#endif
#endif
