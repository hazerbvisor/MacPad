#include "mp_darwinmsg.h"

static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

mp_ipc_status_t mp_darwinmsg_receive(mp_ipc_t *bus, mp_guestdata_t *memory,
                                    uint32_t caller, const mp_darwinmsg_name_t *binding,
                                    uint64_t address, uint64_t capacity,
                                    uint64_t receive_name, uint64_t options) {
    if (!bus || !memory || !caller || !binding || !binding->task || !binding->port ||
        !binding->name || binding->name == UINT32_MAX ||
        !receive_name || receive_name >= UINT32_MAX || options != MP_DARWINMSG_RECEIVE ||
        !address || (address & 3) || !capacity || capacity > MP_GUESTDATA_CAPACITY ||
        (capacity & 3) || capacity - 1 > UINT64_MAX - address)
        return MP_IPC_INVALID;
    if (binding->task != caller || receive_name != binding->name) return MP_IPC_DENIED;
    if (mp_guestdata_check_write(memory, address, (size_t)capacity) != MP_GUESTDATA_OK)
        return MP_IPC_INVALID;

    /* The current bus is a fixed-size, pointer-free value. A zero-capacity
     * receive is NOT a peek: it consumes empty packets. Dequeue in a private
     * snapshot instead. No live queue changes until the guest write succeeds. */
    mp_ipc_t staged = *bus;
    uint8_t bytes[MP_DARWINMSG_MAX_RECEIVE] = {0};
    const size_t id_offset = MP_DARWINMSG_HEADER - 4;
    size_t used;
    mp_ipc_status_t status = mp_ipc_receive(&staged, caller, binding->port,
                                           bytes + id_offset, MP_IPC_MAX_PAYLOAD,
                                           &used, NULL);
    if (status != MP_IPC_OK) return status;
    if (used < 4 || (used & 3)) return MP_IPC_INVALID;
    const size_t message_size = id_offset + used;
    const size_t total = message_size + MP_DARWINMSG_TRAILER;
    if (capacity < total) return MP_IPC_TOO_SMALL;

    /* Destination COPY_SEND arrives as PORT_SEND in the local bits. There
     * is no reply port, voucher, sender task ID or raw bus ID in this ABI. */
    put32(bytes, 17u << 8);
    put32(bytes + 4, (uint32_t)message_size);
    put32(bytes + 12, binding->name);
    put32(bytes + message_size + 4, MP_DARWINMSG_TRAILER); /* format 0, size 8 */
    if (mp_guestdata_write(memory, address, bytes, total) != MP_GUESTDATA_OK)
        return MP_IPC_INVALID;
    *bus = staged;
    return MP_IPC_OK;
}
