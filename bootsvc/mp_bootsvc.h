#ifndef MACPAD_MP_BOOTSVC_H
#define MACPAD_MP_BOOTSVC_H

#include "../darwinabi/mp_darwin.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_BOOTSVC_CAPACITY = 16 };

typedef struct {
    uint64_t ticks;
    uint32_t code;
} mp_bootsvc_event_t;

/* One private, serialized log and virtual nanosecond clock per guest.
 * Treat fields as read-only after initialization. No host clock or log. */
typedef struct {
    uint64_t ticks;
    size_t count;
    uint32_t dropped;
    mp_bootsvc_event_t events[MP_BOOTSVC_CAPACITY];
    int region_empty;
} mp_bootsvc_t;

int mp_bootsvc_init(mp_bootsvc_t *svc);
/* Only the host scheduler sets time. Equal values are allowed, rollback is not. */
int mp_bootsvc_set_time(mp_bootsvc_t *svc, uint64_t ticks);

/* Opt in only while a guest cache region is reserved but empty. Revoke
 * (0) before mapping or discarding it. Default (0) means unknown, not
 * mapped; neither state returns a host or guest address. */
int mp_bootsvc_set_empty_region(mp_bootsvc_t *svc, int empty);

/* Handle a genuine mapped guest SVC stop once, with stable fetch and atomic
 * write callbacks as in mp_cpu_access. State, CPU, memory and trap must be
 * separate. INVALID changes nothing, UNSUPPORTED populates trap only, and
 * RESUME does not advance the PC again. Never dispatch a second ABI after
 * this call. The clock is not advanced by reading it. */
mp_darwin_result mp_bootsvc_handle(mp_bootsvc_t *svc, mp_cpu *cpu,
                                   mp_cpu_stop stop, mp_cpu_access fetch,
                                   mp_cpu_access write, void *context,
                                   mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
