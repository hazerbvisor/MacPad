#ifndef MACPAD_MP_GUESTNAMES_H
#define MACPAD_MP_GUESTNAMES_H

#include "../darwinmsg/mp_darwinmsg.h"
#include "../services/mp_services.h"

/* Fixed session-local lookup plan. Initialize once with a live, host-owned
 * service directory. Do not reset either object, recycle task IDs or alias
 * outputs with private state. Serialize calls with scheduler and bus access. */
typedef enum {
    MP_NAMES_BOUND = 0,
    MP_NAMES_PENDING,
    MP_NAMES_TIMED_OUT,
    MP_NAMES_ABSENT,
    MP_NAMES_DENIED,
    MP_NAMES_INVALID,
    MP_NAMES_LIMIT,
    MP_NAMES_CONSUMED
} mp_names_result_t;

typedef struct {
    uint32_t task, alias;
    size_t length;
    char service[MP_SERVICES_NAME_MAX];
    uint64_t deadline;
    bool timed, consumed;
} mp_names_slot_t;

typedef struct {
    mp_services_t *dir;
    uint64_t last_tick;
    mp_names_slot_t slots[MP_SERVICES_CAPACITY];
} mp_guestnames_t;

int mp_guestnames_init(mp_guestnames_t *names, mp_services_t *dir);

/* Host configuration only. Copy a service key and optional exclusive
 * virtual-tick deadline. NULL means nonblocking, not an infinite wait.
 * Reservation creates no send right. The directory checks key syntax and
 * the live designated client at the actual lookup, not at reservation. */
mp_ipc_status_t mp_guestnames_reserve(mp_guestnames_t *names, uint32_t task,
                                     uint32_t alias, const char *service,
                                     size_t length, const uint64_t *deadline);

/* Poll once when the host-selected caller is ready. For an absolute
 * deadline, now >= deadline wins before a lookup. Only BOUND publishes
 * a binding; it is one-shot, so polling again cannot restore revoked
 * grants or redirect an old alias to a newly registered destination. */
mp_names_result_t mp_guestnames_poll(mp_guestnames_t *names, uint32_t caller,
                                     uint64_t alias, uint64_t now,
                                     mp_darwinmsg_name_t *out);

#endif
