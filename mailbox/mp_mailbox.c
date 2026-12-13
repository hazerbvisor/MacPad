#include "mp_mailbox.h"

static uint64_t decode_le(const uint8_t *bytes, size_t count) {
    uint64_t word = 0;
    for (size_t i = 0; i < count; ++i)
        word |= (uint64_t)bytes[i] << (8 * i);
    return word;
}

int mp_mailbox_read_guest_u64(int (*read)(void *, uint64_t, uint8_t *, size_t),
                              void *ctx, uint64_t address, size_t length,
                              uint64_t *out) {
    if (!read || !out || !length || length > MP_MAILBOX_MAX_BYTES ||
        length - 1 > UINT64_MAX - address)
        return 0;
    uint8_t bytes[MP_MAILBOX_MAX_BYTES] = {0};
    if (read(ctx, address, bytes, length) != 1) return 0;
    *out = decode_le(bytes, length);
    return 1;
}

mp_ipc_status_t mp_mailbox_dispatch(mp_ipc_t *bus, uint32_t task, uint64_t x[31]) {
    /* Check the full guest words before narrowing to host API types. */
    if (!bus || !task || !x || !x[1] || x[1] > UINT32_MAX ||
        x[2] > MP_MAILBOX_MAX_BYTES)
        return MP_IPC_INVALID;

    const uint32_t port = (uint32_t)x[1];
    const size_t length = (size_t)x[2];
    unsigned char bytes[MP_MAILBOX_MAX_BYTES];
    switch (x[16]) {
    case MP_MAILBOX_SEND:
        for (size_t i = 0; i < length; ++i)
            bytes[i] = (unsigned char)(x[0] >> (8 * i));
        return mp_ipc_send(bus, task, port, bytes, length);

    case MP_MAILBOX_RECEIVE: {
        size_t count;
        uint32_t sender;
        mp_ipc_status_t status = mp_ipc_receive(bus, task, port, bytes, length,
                                                &count, &sender);
        if (status != MP_IPC_OK) return status;
        x[0] = decode_le(bytes, count);
        x[2] = count;
        x[3] = sender;
        return MP_IPC_OK;
    }
    default:
        return MP_IPC_INVALID;
    }
}
