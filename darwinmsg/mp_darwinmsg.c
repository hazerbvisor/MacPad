#include "mp_darwinmsg.h"

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

mp_ipc_status_t mp_darwinmsg_send(mp_ipc_t *bus, const mp_guestdata_t *memory,
                                 uint32_t caller, const mp_darwinmsg_name_t *binding,
                                 uint64_t address, uint64_t send_size, uint64_t options) {
    if (!bus || !memory || !caller || !binding || !binding->task ||
        !binding->name || binding->name == UINT32_MAX || !binding->port ||
        options != MP_DARWINMSG_SEND || !address || (address & 3) ||
        send_size < MP_DARWINMSG_HEADER || send_size > MP_DARWINMSG_MAX_SEND ||
        (send_size & 3) || send_size - 1 > UINT64_MAX - address)
        return MP_IPC_INVALID;
    if (binding->task != caller) return MP_IPC_DENIED;

    /* One bounded copy: parsing and queueing use the same guest snapshot. */
    uint8_t bytes[MP_DARWINMSG_MAX_SEND];
    const size_t n = (size_t)send_size;
    if (mp_guestdata_read(memory, address, bytes, n) != MP_GUESTDATA_OK)
        return MP_IPC_INVALID;

    /* Exact equality rejects complex messages, other dispositions, extra
     * local/voucher fields and reserved bits. Inline bytes carry no rights. */
    const uint32_t remote = le32(bytes + 8);
    if (le32(bytes) != MP_DARWINMSG_COPY_SEND || le32(bytes + 4) != n ||
        !remote || remote == UINT32_MAX || le32(bytes + 12) || le32(bytes + 16))
        return MP_IPC_INVALID;
    if (remote != binding->name) return MP_IPC_DENIED;

    /* msgh_id is the last header word. Keep every bit, including the sign.
     * The bus rechecks the current grant, port lifetime and queue capacity. */
    const size_t id_offset = MP_DARWINMSG_HEADER - 4;
    return mp_ipc_send(bus, caller, binding->port, bytes + id_offset, n - id_offset);
}
