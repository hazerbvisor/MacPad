#ifndef MACPAD_MP_IPC_H
#define MACPAD_MP_IPC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded local mailboxes for synthetic guests, NOT a Mach ABI implementation.
 * The scheduler serializes calls and supplies the caller's real task ID.
 * Port IDs are names, not permissions. Task IDs must be nonzero and must
 * not be recycled within a session. The bus belongs to the host only. */
enum {
    MP_IPC_MAX_PORTS = 8,
    MP_IPC_MAX_SENDERS = 8,
    MP_IPC_MAX_DEPTH = 8,
    MP_IPC_MAX_PAYLOAD = 256
};

typedef enum {
    MP_IPC_OK = 0,
    MP_IPC_EMPTY,
    MP_IPC_FULL,
    MP_IPC_DENIED,
    MP_IPC_TOO_SMALL,
    MP_IPC_INVALID,
    MP_IPC_LIMIT,
    MP_IPC_NO_PORT
} mp_ipc_status_t;

/* Exposed for static allocation; treat these fields as private. */
typedef struct {
    uint32_t sender;
    size_t size;
    unsigned char payload[MP_IPC_MAX_PAYLOAD];
} mp_ipc_message_t;

typedef struct {
    uint32_t id, owner;
    uint32_t senders[MP_IPC_MAX_SENDERS];
    size_t capacity, head, count;
    mp_ipc_message_t queue[MP_IPC_MAX_DEPTH];
} mp_ipc_port_t;

typedef struct {
    uint32_t last_id;
    mp_ipc_port_t ports[MP_IPC_MAX_PORTS];
} mp_ipc_t;

void mp_ipc_init(mp_ipc_t *bus);

/* Only the owner can receive, grant/revoke send rights, or destroy a port.
 * No task (even the owner) may send until explicitly granted. */
mp_ipc_status_t mp_ipc_create(mp_ipc_t *bus, uint32_t owner,
                              size_t capacity, uint32_t *out_port);
/* Non-consuming owner query: OK if data is pending (including empty
 * messages), EMPTY if not. Does not probe message sizes or grant rights. */
mp_ipc_status_t mp_ipc_receive_ready(mp_ipc_t *bus, uint32_t owner, uint32_t port);
/* Check current ownership and a live grant without sending or regranting. */
mp_ipc_status_t mp_ipc_check_send(mp_ipc_t *bus, uint32_t owner,
                                  uint32_t port, uint32_t recipient);
mp_ipc_status_t mp_ipc_grant_send(mp_ipc_t *bus, uint32_t caller,
                                  uint32_t port, uint32_t recipient);
mp_ipc_status_t mp_ipc_revoke_send(mp_ipc_t *bus, uint32_t caller,
                                   uint32_t port, uint32_t recipient);
mp_ipc_status_t mp_ipc_destroy(mp_ipc_t *bus, uint32_t caller, uint32_t port);

/* Send copies the payload. A full queue is never overwritten.
 * NULL is allowed for a zero-byte payload, or a zero-capacity destination.
 * Receive requires out_size; out_sender is optional. TOO_SMALL reports the
 * required size without consuming the message. All other failures leave
 * output parameters untouched. The scheduler chooses how to handle EMPTY. */
mp_ipc_status_t mp_ipc_send(mp_ipc_t *bus, uint32_t caller, uint32_t port,
                            const void *bytes, size_t size);
mp_ipc_status_t mp_ipc_receive(mp_ipc_t *bus, uint32_t caller, uint32_t port,
                               void *out, size_t capacity, size_t *out_size,
                               uint32_t *out_sender);

/* Scheduler-only cleanup. Messages sent to surviving tasks stay queued. */
mp_ipc_status_t mp_ipc_task_exit(mp_ipc_t *bus, uint32_t task);

#ifdef __cplusplus
}
#endif
#endif
