#ifndef MACPAD_MP_SERVICES_H
#define MACPAD_MP_SERVICES_H

#include "../ipc/mp_ipc.h"
#include "../scheduler/mp_scheduler.h"

/* Single-session, host-owned fixture directory, not Mach or launchd.
 * Initialize once with a fresh bus and scheduler. Do not reset either under
 * a live directory or recycle task IDs. Calls are serialized by the host.
 * Storage is visible for static allocation only; treat fields as private. */
enum { MP_SERVICES_CAPACITY = 4, MP_SERVICES_NAME_MAX = 63 };

typedef struct {
    uint32_t owner, client, port;
    size_t length;
    char name[MP_SERVICES_NAME_MAX];
} mp_service_entry_t;

typedef struct {
    mp_ipc_t *bus;
    const mp_scheduler *scheduler;
    mp_service_entry_t entries[MP_SERVICES_CAPACITY];
} mp_services_t;

mp_ipc_status_t mp_services_init(mp_services_t *dir, mp_ipc_t *bus,
                                  const mp_scheduler *scheduler);

/* The trusted host supplies both identities, never guest registers. A caller
 * must be READY. Its peer may be READY or BLOCKED. A name is a copied byte
 * span, not a C string: 1..63 case-sensitive ASCII letters, digits, '-' or
 * '_' in nonempty dot-separated components. Outputs change only on success.
 * Registration creates a fresh receive port owned by caller; it cannot take
 * over an existing name or adopt a caller-provided port. */
mp_ipc_status_t mp_services_register(mp_services_t *dir, uint32_t caller,
                                     uint32_t client, const char *name,
                                     size_t length, size_t depth, uint32_t *port);

/* Only the designated client may acquire a send right, and only for itself. */
mp_ipc_status_t mp_services_lookup(mp_services_t *dir, uint32_t caller,
                                   const char *name, size_t length, uint32_t *port);

/* Owner-only close, by exact port ID, not by reusable service name. */
mp_ipc_status_t mp_services_close(mp_services_t *dir, uint32_t caller, uint32_t port);

/* Each endpoint is scoped to the pair. After either participant exits or
 * faults, drop that endpoint, its rights and any queued messages. Call after
 * scheduler slices, before raw mailbox access. The host remains responsible
 * for mp_ipc_task_exit for unrelated ports. No wall-clock timeout. */
mp_ipc_status_t mp_services_expire(mp_services_t *dir);

#endif
