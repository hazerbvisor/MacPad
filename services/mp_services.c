#include "mp_services.h"

#include <string.h>

static int initialized(const mp_services_t *dir)
{
    return dir && dir->scheduler && dir->bus;
}

static int live(const mp_services_t *dir, uint32_t id)
{
    const mp_task_state state = mp_sched_state(dir->scheduler, id);
    return state == MP_TASK_READY || state == MP_TASK_BLOCKED;
}

static int valid_name(const char *name, size_t length)
{
    if (!name || !length || length > MP_SERVICES_NAME_MAX) return 0;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char ch = (unsigned char)name[i];
        if (ch == '.') {
            if (!i || i + 1 == length || name[i - 1] == '.') return 0;
        } else if (!(('a' <= ch && ch <= 'z') || ('A' <= ch && ch <= 'Z') ||
                     ('0' <= ch && ch <= '9') || ch == '-' || ch == '_')) {
            return 0;
        }
    }
    return 1;
}

static mp_service_entry_t *named(mp_services_t *dir, const char *name, size_t length)
{
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_service_entry_t *e = &dir->entries[i];
        if (e->port && e->length == length && !memcmp(e->name, name, length)) return e;
    }
    return NULL;
}

mp_ipc_status_t mp_services_init(mp_services_t *dir, mp_ipc_t *bus,
                                  const mp_scheduler *scheduler)
{
    if (!dir || !bus || !scheduler) return MP_IPC_INVALID;
    *dir = (mp_services_t){ .bus = bus, .scheduler = scheduler };
    return MP_IPC_OK;
}

static mp_ipc_status_t retire(mp_services_t *dir, mp_service_entry_t *e)
{
    const mp_ipc_status_t status = mp_ipc_destroy(dir->bus, e->owner, e->port);
    /* The host may have already performed mp_ipc_task_exit. */
    if (status == MP_IPC_OK || status == MP_IPC_NO_PORT) *e = (mp_service_entry_t){0};
    return status;
}

mp_ipc_status_t mp_services_expire(mp_services_t *dir)
{
    if (!initialized(dir)) return MP_IPC_INVALID;
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_service_entry_t *e = &dir->entries[i];
        if (!e->port || (live(dir, e->owner) && live(dir, e->client))) continue;
        const mp_ipc_status_t status = retire(dir, e);
        if (status != MP_IPC_OK && status != MP_IPC_NO_PORT) return status;
    }
    return MP_IPC_OK;
}

mp_ipc_status_t mp_services_register(mp_services_t *dir, uint32_t caller,
                                     uint32_t client, const char *name,
                                     size_t length, size_t depth, uint32_t *port)
{
    if (!initialized(dir) || !caller || !client || !port || !valid_name(name, length) ||
        !depth || depth > MP_IPC_MAX_DEPTH) return MP_IPC_INVALID;
    if (caller == client || mp_sched_state(dir->scheduler, caller) != MP_TASK_READY ||
        !live(dir, client)) return MP_IPC_DENIED;
    mp_ipc_status_t status = mp_services_expire(dir);
    if (status != MP_IPC_OK) return status;
    if (named(dir, name, length)) return MP_IPC_DENIED;
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_service_entry_t *e = &dir->entries[i];
        if (e->port) continue;
        uint32_t id;
        status = mp_ipc_create(dir->bus, caller, depth, &id);
        if (status != MP_IPC_OK) return status;
        e->owner = caller;
        e->client = client;
        e->port = id;
        e->length = length;
        memcpy(e->name, name, length);
        *port = id;
        return MP_IPC_OK;
    }
    return MP_IPC_LIMIT;
}

mp_ipc_status_t mp_services_lookup(mp_services_t *dir, uint32_t caller,
                                   const char *name, size_t length, uint32_t *port)
{
    if (!initialized(dir) || !caller || !port || !valid_name(name, length)) return MP_IPC_INVALID;
    if (mp_sched_state(dir->scheduler, caller) != MP_TASK_READY) return MP_IPC_DENIED;
    mp_ipc_status_t status = mp_services_expire(dir);
    if (status != MP_IPC_OK) return status;
    mp_service_entry_t *e = named(dir, name, length);
    if (!e) return MP_IPC_NO_PORT;
    if (caller != e->client) return MP_IPC_DENIED;
    /* The bus rechecks the exact port and receive owner before granting. */
    status = mp_ipc_grant_send(dir->bus, e->owner, e->port, caller);
    if (status == MP_IPC_OK) *port = e->port;
    if (status == MP_IPC_NO_PORT) *e = (mp_service_entry_t){0};
    return status;
}

mp_ipc_status_t mp_services_close(mp_services_t *dir, uint32_t caller, uint32_t port)
{
    if (!initialized(dir) || !caller || !port) return MP_IPC_INVALID;
    if (mp_sched_state(dir->scheduler, caller) != MP_TASK_READY) return MP_IPC_DENIED;
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_service_entry_t *e = &dir->entries[i];
        if (e->port == port)
            return caller == e->owner ? retire(dir, e) : MP_IPC_DENIED;
    }
    return MP_IPC_NO_PORT;
}
