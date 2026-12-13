#ifndef MACPAD_MP_CLOCKPAGE_H
#define MACPAD_MP_CLOCKPAGE_H

#include "../darwinabi/mp_darwin.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Guest virtual address, never a host pointer. */
#define MP_CLOCKPAGE_BASE UINT64_C(0xfffffc000)
#define MP_CLOCKPAGE_ABSTIME UINT64_C(0xfffffffd)

/* Zero-initialize one per virtual clock. Caller serializes all access,
 * advances only between CPU slices and keeps buffers and state disjoint. */
typedef struct {
    uint64_t absolute, sleep;
} mp_clockpage_t;

/* Both inputs are cumulative virtual ticks (ns). No rollback or sum wrap. */
int mp_clockpage_update(mp_clockpage_t *page, uint64_t absolute, uint64_t sleep);

/* mp_cpu_access for DATA READ only, context is an mp_clockpage_t *.
 * Exact field loads only. No code, writes or hardware counter accesses. */
int mp_clockpage_read(void *context, uint64_t address, uint8_t *bytes, size_t size);

/* Opt in only for guests routed to a private startup event log. Same
 * context and permissions as above, plus one 32-bit guest trace status. */
int mp_clockpage_read_traced(void *context, uint64_t address, uint8_t *bytes, size_t size);

/* Only a retired svc #0x80 with zero-extended W16=-3. On RESUME, X0 is
 * absolute time, not continuous time. PC is already advanced. Unsupported
 * changes trap only; invalid changes nothing. No other ABI dispatch. */
mp_darwin_result mp_clockpage_handle(const mp_clockpage_t *page, mp_cpu *cpu,
                                     mp_cpu_stop stop, mp_cpu_access fetch,
                                     void *context, mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
