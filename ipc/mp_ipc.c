#include "mp_ipc.h"

#include <string.h>

void mp_ipc_init(mp_ipc_t *bus) {
    if (bus) memset(bus, 0, sizeof(*bus));
}

static mp_ipc_status_t lookup(mp_ipc_t *bus, uint32_t caller, uint32_t id,
                              mp_ipc_port_t **out) {
    if (!bus || !caller || !id) return MP_IPC_INVALID;
    for (size_t i = 0; i < MP_IPC_MAX_PORTS; ++i) {
        if (bus->ports[i].id == id) {
            *out = &bus->ports[i];
            return MP_IPC_OK;
        }
    }
    return MP_IPC_NO_PORT;
}

static mp_ipc_status_t owned(mp_ipc_t *bus, uint32_t caller, uint32_t id,
                             mp_ipc_port_t **out) {
    mp_ipc_status_t status = lookup(bus, caller, id, out);
    if (status != MP_IPC_OK) return status;
    return (*out)->owner == caller ? MP_IPC_OK : MP_IPC_DENIED;
}

mp_ipc_status_t mp_ipc_create(mp_ipc_t *bus, uint32_t owner,
                              size_t capacity, uint32_t *out_port) {
    if (!bus || !owner || !out_port || !capacity || capacity > MP_IPC_MAX_DEPTH)
        return MP_IPC_INVALID;

    /* Don't let a stale port name identify a new endpoint, even on wrap. */
    if (bus->last_id == UINT32_MAX) return MP_IPC_LIMIT;
    for (size_t i = 0; i < MP_IPC_MAX_PORTS; ++i) {
        mp_ipc_port_t *p = &bus->ports[i];
        if (p->id) continue;
        p->id = ++bus->last_id;
        p->owner = owner;
        p->capacity = capacity;
        *out_port = p->id;
        return MP_IPC_OK;
    }
    return MP_IPC_LIMIT;
}

static uint32_t *find_sender(mp_ipc_port_t *p, uint32_t task) {
    for (size_t i = 0; i < MP_IPC_MAX_SENDERS; ++i)
        if (p->senders[i] == task) return &p->senders[i];
    return NULL;
}

mp_ipc_status_t mp_ipc_receive_ready(mp_ipc_t *bus, uint32_t owner, uint32_t port) {
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, owner, port, &p);
    if (status != MP_IPC_OK) return status;
    return p->count ? MP_IPC_OK : MP_IPC_EMPTY;
}

mp_ipc_status_t mp_ipc_check_send(mp_ipc_t *bus, uint32_t owner,
                                  uint32_t port, uint32_t recipient) {
    if (!recipient) return MP_IPC_INVALID;
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, owner, port, &p);
    if (status != MP_IPC_OK) return status;
    return find_sender(p, recipient) ? MP_IPC_OK : MP_IPC_DENIED;
}

mp_ipc_status_t mp_ipc_grant_send(mp_ipc_t *bus, uint32_t caller,
                                  uint32_t port, uint32_t recipient) {
    if (!recipient) return MP_IPC_INVALID;
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, caller, port, &p);
    if (status != MP_IPC_OK) return status;
    if (find_sender(p, recipient)) return MP_IPC_OK;
    uint32_t *slot = find_sender(p, 0);
    if (!slot) return MP_IPC_LIMIT;
    *slot = recipient;
    return MP_IPC_OK;
}

mp_ipc_status_t mp_ipc_revoke_send(mp_ipc_t *bus, uint32_t caller,
                                   uint32_t port, uint32_t recipient) {
    if (!recipient) return MP_IPC_INVALID;
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, caller, port, &p);
    if (status != MP_IPC_OK) return status;
    uint32_t *slot = find_sender(p, recipient);
    if (slot) *slot = 0;
    return MP_IPC_OK;
}

mp_ipc_status_t mp_ipc_destroy(mp_ipc_t *bus, uint32_t caller, uint32_t port) {
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, caller, port, &p);
    if (status != MP_IPC_OK) return status;
    memset(p, 0, sizeof(*p));
    return MP_IPC_OK;
}

mp_ipc_status_t mp_ipc_send(mp_ipc_t *bus, uint32_t caller, uint32_t port,
                            const void *bytes, size_t size) {
    if ((!bytes && size) || size > MP_IPC_MAX_PAYLOAD) return MP_IPC_INVALID;
    mp_ipc_port_t *p;
    mp_ipc_status_t status = lookup(bus, caller, port, &p);
    if (status != MP_IPC_OK) return status;
    if (!find_sender(p, caller)) return MP_IPC_DENIED;
    if (p->count == p->capacity) return MP_IPC_FULL;

    mp_ipc_message_t *msg = &p->queue[(p->head + p->count) % p->capacity];
    msg->sender = caller;
    msg->size = size;
    if (size) memcpy(msg->payload, bytes, size);
    ++p->count;
    return MP_IPC_OK;
}

mp_ipc_status_t mp_ipc_receive(mp_ipc_t *bus, uint32_t caller, uint32_t port,
                               void *out, size_t capacity, size_t *out_size,
                               uint32_t *out_sender) {
    if ((!out && capacity) || !out_size) return MP_IPC_INVALID;
    mp_ipc_port_t *p;
    mp_ipc_status_t status = owned(bus, caller, port, &p);
    if (status != MP_IPC_OK) return status;
    if (!p->count) return MP_IPC_EMPTY;

    mp_ipc_message_t *msg = &p->queue[p->head];
    *out_size = msg->size;
    if (msg->size > capacity) return MP_IPC_TOO_SMALL;
    if (msg->size) memcpy(out, msg->payload, msg->size);
    if (out_sender) *out_sender = msg->sender;
    memset(msg, 0, sizeof(*msg));
    p->head = (p->head + 1) % p->capacity;
    --p->count;
    return MP_IPC_OK;
}

mp_ipc_status_t mp_ipc_task_exit(mp_ipc_t *bus, uint32_t task) {
    if (!bus || !task) return MP_IPC_INVALID;
    for (size_t i = 0; i < MP_IPC_MAX_PORTS; ++i) {
        mp_ipc_port_t *p = &bus->ports[i];
        if (!p->id) continue;
        if (p->owner == task) {
            memset(p, 0, sizeof(*p));
        } else {
            uint32_t *slot = find_sender(p, task);
            if (slot) *slot = 0;
        }
    }
    return MP_IPC_OK;
}
