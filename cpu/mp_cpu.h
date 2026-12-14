#ifndef MACPAD_CPU_H
#define MACPAD_CPU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* X31 is SP or the zero register depending on the encoding. */
typedef struct {
    uint64_t x[31], sp, pc;
    uint32_t nzcv; /* Bits 31:28, retained across mapped execution slices. */
    uint64_t tpidr_el0; /* Opaque per-guest-thread value. Never a host register. */
    uint64_t tpidrro_el0; /* Guest thread data base; read-only to EL0. */
} mp_cpu;

typedef enum {
    MP_CPU_SVC,          /* svc #0x80: PC now points past the instruction. */
    MP_CPU_EXIT,         /* RET to zero: synthetic fixture exit. */
    MP_CPU_LIMIT,        /* Instruction budget consumed. Resume from pc. */
    MP_CPU_FAULT,        /* Invalid alignment, range or memory access. */
    MP_CPU_UNSUPPORTED   /* Instruction outside the implemented subset. */
} mp_cpu_stop;

/* Execute at most budget instructions in a contiguous little-endian text
   mapping. No guest pointers are interpreted as host pointers. This fixture
   engine is NOT a full CPU: see README.md for supported instructions. */
mp_cpu_stop mp_cpu_run(mp_cpu *cpu, const uint8_t *text, size_t size,
                       uint64_t guest_base, size_t budget);

/* Access one complete guest span. Fetch/read fill bytes; write consumes bytes
   and must not change memory on failure. Return exactly 1 on success. These
   temporary buffers must not escape the call. Do not mutate the CPU here. */
typedef int (*mp_cpu_access)(void *context, uint64_t address, uint8_t *bytes,
                             size_t length);

/* Mapped fixture interpreter. Fetch is required; a missing data callback
   faults only when used. A fault leaves the offending instruction unretired.
   A branch target's mapping is checked when the next fetch is attempted. */
mp_cpu_stop mp_cpu_run_mapped(mp_cpu *cpu, size_t budget, mp_cpu_access fetch,
                              mp_cpu_access read, mp_cpu_access write,
                              void *context);

/* Optional host-controlled accelerator. Each callback is given one straight-
   line block of validated arithmetic instructions, excluding control flow.
   Return 1 after applying the block to x and sp only, or return 0 for a
   transparent interpreter fallback. The engine owns pc and the budget. */
typedef int (*mp_cpu_backend)(void *context, mp_cpu *state, const uint8_t *text,
                              size_t size);
mp_cpu_stop mp_cpu_run_with_backend(mp_cpu *cpu, const uint8_t *text, size_t size,
                                    uint64_t guest_base, size_t budget,
                                    mp_cpu_backend backend, void *context);

/* Mapped equivalent. A NULL backend selects strict single-step fetching.
   With a backend, instruction fetch may look ahead within the budget; fetch
   must supply stable guest code and not depend on the live register bank.
   Every attempted instruction is fetched once. No read/write, trap or branch
   goes through the backend. The two contexts are independent. The backend
   receives temporary arithmetic-only text (1..64 words; size in bytes) and
   scratch state; do not retain either pointer or change guest memory. */
mp_cpu_stop mp_cpu_run_mapped_with_backend(mp_cpu *cpu, size_t budget,
                                          mp_cpu_access fetch, mp_cpu_access read,
                                          mp_cpu_access write, void *context,
                                          mp_cpu_backend backend, void *backend_context);

/* Translate one straight-line block to a position-independent AArch64 leaf
   with ABI void(mp_cpu *). Writes ordinary, non-executable data only.
   Set output to NULL to measure. Returns 0 on invalid input or insufficient
   capacity; the output buffer is not modified on failure. Do not overlap
   source and destination buffers. */
size_t mp_cpu_emit_arm64(const uint8_t *text, size_t size, uint8_t *output,
                         size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
