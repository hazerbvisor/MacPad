#ifndef MACPAD_MP_MAILBOX_H
#define MACPAD_MP_MAILBOX_H

#include "../ipc/mp_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register-only convention for MacPad's own fixtures, NOT a Mach ABI. */
enum {
    MP_MAILBOX_SEND = 1,
    MP_MAILBOX_RECEIVE = 2,
    MP_MAILBOX_MAX_BYTES = 8
};

/* Copy a 1..8 byte little-endian fixture argument before committing service
 * side effects. The callback must validate the entire span in the caller's
 * guest mapping, copy all requested bytes and return 1, or fail. It must not
 * retain the scratch pointer. On failure return 0 without changing *out. */
int mp_mailbox_read_guest_u64(int (*read)(void *, uint64_t, uint8_t *, size_t),
                              void *ctx, uint64_t address, size_t length,
                              uint64_t *out);

/* Dispatch after an SVC stop with the host scheduler's task ID and cpu.x.
 * x16: operation, x1: port, x2: send length or receive capacity (0..8).
 * SEND copies x0, low byte first. RECEIVE returns a zero-extended x0,
 * actual count in x2 and sender in x3. No other registers are changed.
 * Errors leave all registers untouched. On MP_IPC_EMPTY retry this call
 * when runnable, before resuming the CPU. The scheduler serializes calls. */
mp_ipc_status_t mp_mailbox_dispatch(mp_ipc_t *bus, uint32_t task, uint64_t x[31]);

#ifdef __cplusplus
}
#endif
#endif
