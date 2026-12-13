#ifndef MACPAD_MP_GUESTINIT_H
#define MACPAD_MP_GUESTINIT_H

#include "../darwinabi/mp_darwin.h"
#include "../darwinmsg/mp_darwinmsg.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MP_GUESTINIT_RO UINT64_C(0xfffff4000)
#define MP_GUESTINIT_TASK_SELF (UINT64_MAX - 27)
#define MP_GUESTINIT_REPLY_PORT (UINT64_MAX - 25)

/* One per serialized bootstrap. The trusted caller reserves both distinct
 * numeric names in this task and an owner ID for the virtual kernel on the
 * bus. The names are not bus IDs. Keep these fields private to the host. */
typedef struct {
    mp_ipc_t *bus;
    uint32_t kernel;
    mp_darwinmsg_name_t self, reply;
    uint8_t page_shift;
} mp_guestinit;

/* Use a fresh output; keep its bus and task IDs live until close. This
 * version models matching guest/user page sizes: 4 or 16 KiB only. */
int mp_guestinit_open(mp_guestinit *g, mp_ipc_t *bus, uint32_t kernel,
                      uint32_t task, uint32_t self, uint32_t reply, uint8_t shift);
/* Close before normal IPC task cleanup, even after a failed startup. */
void mp_guestinit_close(mp_guestinit *g);

/* Layout-v1 ARM64 guest data only. Exact one-byte field reads. */
int mp_guestinit_read(void *g, uint64_t address, uint8_t *bytes, size_t length);

/* The active guest comes from the scheduler. Route genuine SVC stops once,
 * with the same instruction mapping; do not dispatch a second handler on
 * failure. Only the first task-self and first subsequent reply are modeled.
 * INVALID changes nothing, UNSUPPORTED changes only trap. RESUME writes
 * X0 and trap; a zero reply on bus exhaustion allocates no right. */
mp_darwin_result mp_guestinit_handle(mp_guestinit *g, uint32_t caller, mp_cpu *cpu,
                                     mp_cpu_stop stop, mp_cpu_access fetch,
                                     void *ctx, mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
