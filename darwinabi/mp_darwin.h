#ifndef MACPAD_MP_DARWIN_H
#define MACPAD_MP_DARWIN_H

#include "../cpu/mp_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Separate from the project's private scheduler/guestcall fixture numbers.
 * The host must choose a single ABI for each guest, never dispatch twice. */
typedef enum {
    MP_DARWIN_BSD, MP_DARWIN_INDIRECT, MP_DARWIN_MACH, MP_DARWIN_PLATFORM
} mp_darwin_kind;

typedef struct {
    uint64_t pc, resume_pc, raw_x16;
    int32_t number; /* Signed low 32 bits of X16. Zero denotes indirect. */
    mp_darwin_kind kind;
} mp_darwin_trap;

enum { MP_DARWIN_CAPACITY = 1024 };
typedef struct {
    size_t size;
    uint8_t bytes[MP_DARWIN_CAPACITY];
} mp_darwin_stream;

typedef struct {
    uint32_t pid; /* Positive synthetic ID supplied by the harness. */
    mp_darwin_stream out, err;
    uint8_t exited, status;
} mp_darwin_guest;

typedef enum {
    MP_DARWIN_INVALID,     /* Bad host arguments, state or trap provenance. */
    MP_DARWIN_UNSUPPORTED, /* Valid trap, reported but not serviced. Stop. */
    MP_DARWIN_RESUME,      /* Returns a virtual result or guest errno. */
    MP_DARWIN_EXITED       /* Guest-only exit. Never resume this context. */
} mp_darwin_result;

int mp_darwin_init(mp_darwin_guest *guest, uint32_t pid);

/* After an actual MP_CPU_SVC stop, recheck the retired instruction using
 * the same stable fetch mapping. Return 1 and populate trap on success,
 * including unsupported calls; otherwise return 0 and leave trap unchanged. */
int mp_darwin_decode(const mp_cpu *cpu, mp_cpu_stop stop, mp_cpu_access fetch,
                     void *context, mp_darwin_trap *trap);

/* Use one guest per task, serialized, with disjoint CPU, guest and trap.
 * Access callbacks follow mp_cpu_access and receive only guest addresses.
 * Pass the stop exactly once. INVALID changes nothing; UNSUPPORTED changes
 * only trap. RESUME changes trap, X0/X1, C and optionally a virtual stream.
 * EXITED records trap + exit status; PC always stays at the CPU resume PC.
 * Never invokes host services or interprets register values as pointers. */
mp_darwin_result mp_darwin_handle(mp_darwin_guest *guest, mp_cpu *cpu,
                                  mp_cpu_stop stop, mp_cpu_access fetch,
                                  mp_cpu_access read, void *context,
                                  mp_darwin_trap *trap);

/* Opt-in ARM64 thread-data service, used INSTEAD of mp_darwin_handle
 * for a platform stop. The caller supplies the active thread's assigned
 * two-slot (or larger) guest area, never a base derived from this trap.
 * thread_base must be nonzero, 8-byte aligned, stable and distinct per
 * thread. No mapping is granted or dereferenced by this service.
 * INVALID changes nothing, UNSUPPORTED reports only the trap. RESUME
 * changes trap and either guest TPIDRRO_EL0 (X3=2) or X0 (X3=3). */
mp_darwin_result mp_darwin_handle_tsd(const mp_darwin_guest *guest, mp_cpu *cpu,
                                      mp_cpu_stop stop, mp_cpu_access fetch,
                                      void *context, uint64_t thread_base,
                                      mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
