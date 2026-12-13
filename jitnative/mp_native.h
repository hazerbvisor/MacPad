#ifndef MACPAD_NATIVE_JIT_H
#define MACPAD_NATIVE_JIT_H
#include "mp_cpu.h"

typedef struct mp_native mp_native;

/* Optional host-only prototype: a single Apple Silicon macOS development
 * thread with documented MAP_JIT and thread write-protection support.
 * Not for processes using Apple's JIT callback allowlist. Use and destroy
 * on the creating thread only. Returns NULL when unavailable.
 * There is no iOS/iPadOS implementation or permission request. */
mp_native *mp_native_create(void);
void mp_native_destroy(mp_native *native);
/* Reason for the last create failure on this thread; empty on success. */
const char *mp_native_unavailable_reason(void);
int mp_native_backend(void *opaque, mp_cpu *cpu, const uint8_t *text, size_t length);
/* Saturating counters for the owner thread. NULL returns zero. Each returned
 * native leaf is one run and either one executable-slot hit or one successful
 * miss. Invalid/unsupported owner calls are rejects, never hits or misses. */
uint64_t mp_native_run_count(const mp_native *native);
uint64_t mp_native_hit_count(const mp_native *native);
uint64_t mp_native_miss_count(const mp_native *native);
uint64_t mp_native_reject_count(const mp_native *native);

#endif
