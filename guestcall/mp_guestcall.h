#ifndef MACPAD_MP_GUESTCALL_H
#define MACPAD_MP_GUESTCALL_H

#include "../guestdata/mp_guestdata.h"
#include "../guestfs/mp_guestfs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Private operations for MacPad fixtures only. Not Darwin syscall numbers. */
enum {
    MP_GUESTCALL_OPEN = 1,  /* X0=path VA, X1=bytes -> X0=handle, X1=file length */
    MP_GUESTCALL_PREAD,     /* X0=handle, X1=offset, X2=dst VA, X3=capacity -> X0=count */
    MP_GUESTCALL_CONFIG,    /* X0=path VA, X1=bytes, X2=dst VA, X3=capacity -> X0=count */
    MP_GUESTCALL_CLOSE      /* X0=handle -> X0=0 */
};

typedef enum {
    MP_GUESTCALL_OK = MP_GUESTFS_OK,
    MP_GUESTCALL_INVALID = MP_GUESTFS_INVALID,
    MP_GUESTCALL_NOT_FOUND = MP_GUESTFS_NOT_FOUND,
    MP_GUESTCALL_BAD_HANDLE = MP_GUESTFS_BAD_HANDLE,
    MP_GUESTCALL_RANGE = MP_GUESTFS_RANGE,
    MP_GUESTCALL_LIMIT = MP_GUESTFS_LIMIT,
    MP_GUESTCALL_FULL = MP_GUESTFS_FULL,
    MP_GUESTCALL_SOURCE,
    MP_GUESTCALL_DESTINATION,
    MP_GUESTCALL_TOO_SMALL,
    MP_GUESTCALL_EMPTY
} mp_guestcall_status_t;

/* Call after a fixture trap. The host supplies the scheduled owner and that
 * task's guest mapping, never a guest-provided identity or host pointer.
 * Keep fs, memory and x disjoint and stable; serialize all operations.
 * Pass exact path bytes without a NUL. CONFIG requires a complete nonempty
 * file. PREAD permits short reads and zero capacity. Every nonzero output
 * capacity must fit one RW region. On error nothing is committed; on success
 * only the indicated registers and actual destination bytes change. */
mp_guestcall_status_t mp_guestcall_dispatch(mp_guestfs_t *fs, mp_guestdata_t *memory,
                                           uint32_t owner, uint64_t operation,
                                           uint64_t x[31]);

#ifdef __cplusplus
}
#endif
#endif
