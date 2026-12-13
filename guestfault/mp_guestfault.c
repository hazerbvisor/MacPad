#include "mp_guestfault.h"

void mp_guestfault_init(mp_guestfault_t *log) {
    if (log) *log = (mp_guestfault_t){0};
}

static const mp_guestfault_entry_t *find(const mp_guestfault_t *log, uint32_t task) {
    for (size_t i = 0; i < log->count; ++i)
        if (log->entries[i].task == task) return &log->entries[i];
    return NULL;
}

mp_guestfault_status_t mp_guestfault_record(mp_guestfault_t *log, uint32_t task,
                                            uint64_t image_base, uint64_t image_size,
                                            uint64_t guest_pc, uint64_t kind,
                                            uint64_t operation, uint64_t code) {
    if (!log || log->count > MP_GUESTFAULT_CAPACITY || !task ||
        !image_size || image_size > UINT32_MAX || image_size - 1 > UINT64_MAX - image_base ||
        !code || code > UINT8_MAX || operation > UINT8_MAX ||
        !((kind == MP_GUESTFAULT_STOP && !operation) ||
          (kind == MP_GUESTFAULT_SERVICE && operation)))
        return MP_GUESTFAULT_INVALID;
    if (find(log, task)) return MP_GUESTFAULT_DUPLICATE;
    if (log->count == MP_GUESTFAULT_CAPACITY) return MP_GUESTFAULT_FULL;

    uint32_t offset = MP_GUESTFAULT_OUTSIDE;
    if (guest_pc >= image_base && guest_pc - image_base < image_size)
        offset = (uint32_t)(guest_pc - image_base);
    log->entries[log->count++] = (mp_guestfault_entry_t){
        .task = task, .pc_offset = offset, .kind = (uint8_t)kind,
        .operation = (uint8_t)operation, .code = (uint8_t)code
    };
    return MP_GUESTFAULT_OK;
}

mp_guestfault_status_t mp_guestfault_get(const mp_guestfault_t *log, uint32_t task,
                                         mp_guestfault_entry_t *out) {
    if (!log || log->count > MP_GUESTFAULT_CAPACITY || !task || !out)
        return MP_GUESTFAULT_INVALID;
    const mp_guestfault_entry_t *e = find(log, task);
    if (!e) return MP_GUESTFAULT_NOT_FOUND;
    *out = *e;
    return MP_GUESTFAULT_OK;
}
