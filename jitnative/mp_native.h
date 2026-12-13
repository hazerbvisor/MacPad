#ifndef MACPAD_NATIVE_JIT_H
#define MACPAD_NATIVE_JIT_H
#include "mp_cpu.h"

typedef struct mp_native mp_native;

/* Optional host-only prototype: a single Apple Silicon macOS development
 * thread with documented MAP_JIT support. Returns NULL when unavailable.
 * There is no iOS/iPadOS implementation or permission request. */
mp_native *mp_native_create(void);
void mp_native_destroy(mp_native *native);
const char *mp_native_unavailable_reason(void);
int mp_native_backend(void *opaque, mp_cpu *cpu, const uint8_t *text, size_t length);
uint64_t mp_native_run_count(const mp_native *native);

#endif
