#include "mp_guestnames.h"

#include <string.h>

int mp_guestnames_init(mp_guestnames_t *names, mp_services_t *dir) {
    if (!names || !dir) return 0;
    *names = (mp_guestnames_t){.dir = dir};
    return 1;
}

mp_ipc_status_t mp_guestnames_reserve(mp_guestnames_t *names, uint32_t task,
                                     uint32_t alias, const char *service,
                                     size_t length, const uint64_t *deadline) {
    if (!names || !names->dir || !task || !alias || alias == UINT32_MAX ||
        !service || !length || length > MP_SERVICES_NAME_MAX) return MP_IPC_INVALID;
    mp_names_slot_t *free_slot = NULL;
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_names_slot_t *s = &names->slots[i];
        if (!s->task) free_slot = s;
        /* Prevent both alias reuse and a second lookup under a new alias. */
        if (s->task == task && (s->alias == alias ||
            (s->length == length && !memcmp(s->service, service, length))))
            return MP_IPC_DENIED;
    }
    if (!free_slot) return MP_IPC_LIMIT;
    *free_slot = (mp_names_slot_t){
        .task = task, .alias = alias, .length = length,
        .timed = deadline != NULL, .deadline = deadline ? *deadline : 0
    };
    memcpy(free_slot->service, service, length);
    return MP_IPC_OK;
}

mp_names_result_t mp_guestnames_poll(mp_guestnames_t *names, uint32_t caller,
                                     uint64_t alias, uint64_t now,
                                     mp_darwinmsg_name_t *out) {
    if (!names || !names->dir || !caller || !alias || alias >= UINT32_MAX ||
        !out || now < names->last_tick) return MP_NAMES_INVALID;
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        mp_names_slot_t *s = &names->slots[i];
        if (s->task != caller || s->alias != alias) continue;
        names->last_tick = now;
        if (s->consumed) return MP_NAMES_CONSUMED;
        if (s->timed && now >= s->deadline) return MP_NAMES_TIMED_OUT;
        uint32_t port;
        switch (mp_services_lookup(names->dir, caller, s->service, s->length, &port)) {
        case MP_IPC_OK:
            *out = (mp_darwinmsg_name_t){.task = caller, .name = s->alias, .port = port};
            s->consumed = true;
            return MP_NAMES_BOUND;
        case MP_IPC_NO_PORT: return s->timed ? MP_NAMES_PENDING : MP_NAMES_ABSENT;
        case MP_IPC_DENIED: return MP_NAMES_DENIED;
        case MP_IPC_LIMIT: return MP_NAMES_LIMIT;
        default: return MP_NAMES_INVALID;
        }
    }
    return MP_NAMES_DENIED;
}
