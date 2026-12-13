#ifndef MACPAD_MP_DARWINMSG_H
#define MACPAD_MP_DARWINMSG_H

#include "../guestdata/mp_guestdata.h"
#include "../ipc/mp_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_DARWINMSG_SEND = 1,
    MP_DARWINMSG_RECEIVE = 2,
    MP_DARWINMSG_COPY_SEND = 19,
    MP_DARWINMSG_HEADER = 24,
    MP_DARWINMSG_TRAILER = 8,
    MP_DARWINMSG_MAX_INLINE = MP_IPC_MAX_PAYLOAD - 4,
    MP_DARWINMSG_MAX_SEND = MP_DARWINMSG_HEADER + MP_DARWINMSG_MAX_INLINE,
    MP_DARWINMSG_MAX_RECEIVE = MP_DARWINMSG_MAX_SEND + MP_DARWINMSG_TRAILER
};

/* One host-owned, task-local name, not a grant. port is a MacPad bus ID.
 * The host supplies the active caller, that caller's private mapping and
 * binding from the same session. Never construct a binding from guest data. */
typedef struct {
    uint32_t task, name, port;
} mp_darwinmsg_name_t;

/* One-way, inline, COPY_SEND only. On success the queue contains the four
 * little-endian message ID bytes followed by the inline data. The bus tags
 * the message with caller. No destination name or header rights are copied.
 * Serialize as for mp_ipc_send. Failure changes neither bus nor guest memory.
 * Return values are MacPad statuses, NOT Darwin mach_msg_return_t values. */
mp_ipc_status_t mp_darwinmsg_send(mp_ipc_t *bus, const mp_guestdata_t *memory,
                                 uint32_t caller, const mp_darwinmsg_name_t *binding,
                                 uint64_t address, uint64_t send_size, uint64_t options);

/* Receive from a dedicated inline-message queue into one writable guest
 * region. The local name comes from the receiver's binding. On success,
 * msgh_size excludes the trailing eight-byte format-0 trailer. Serialize
 * all access to the bus and guest memory together. The distinct host-owned
 * bus, mapping and binding must not alias. Errors change neither object. */
mp_ipc_status_t mp_darwinmsg_receive(mp_ipc_t *bus, mp_guestdata_t *memory,
                                    uint32_t caller, const mp_darwinmsg_name_t *binding,
                                    uint64_t address, uint64_t capacity,
                                    uint64_t receive_name, uint64_t options);

#ifdef __cplusplus
}
#endif
#endif
