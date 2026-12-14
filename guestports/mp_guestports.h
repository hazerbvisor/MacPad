#ifndef MACPAD_MP_GUESTPORTS_H
#define MACPAD_MP_GUESTPORTS_H

#include "../guestinit/mp_guestinit.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MP_GUESTPORTS_ALLOCATE (UINT64_MAX - 15)
#define MP_GUESTPORTS_DEALLOC  (UINT64_MAX - 17)
#define MP_GUESTPORTS_MOD_REFS (UINT64_MAX - 18)
#define MP_GUESTPORTS_MOVE     (UINT64_MAX - 19)
#define MP_GUESTPORTS_INSERT   (UINT64_MAX - 20)
#define MP_GUESTPORTS_MSG2     (UINT64_MAX - 46)

#define MP_GUESTPORTS_KQUEUE UINT64_C(362)
#define MP_GUESTPORTS_KEVENT UINT64_C(363)
#define MP_GUESTPORTS_CLOSE  UINT64_C(6)

/* The owner supplies one whole, stable guest memory window or NULL. Never
 * treat the address itself as a host pointer. No pointer survives the call. */
typedef uint8_t *(*mp_guestports_span)(void *ctx, uint64_t address, size_t size,
                                      int writable);

/* One opt-in virtual kqueue, one watched set, no host resources. */
typedef struct {
    uint64_t cookie;
    uint32_t fd, set;
    uint8_t active, armed;
} mp_guestports_events;

/* Private, serialized per-task state. Names never escape this task. */
typedef struct mp_guestports {
    mp_guestinit *task;
    mp_darwinmsg_name_t names[MP_IPC_MAX_PORTS];
    /* A live set has no port: its members own the queues. Closing a
     * receiver leaves a dead name until its last reference is dropped. */
    uint32_t member_of[MP_IPC_MAX_PORTS]; /* one local set name or null */
    uint8_t next_member[MP_IPC_MAX_PORTS]; /* per-set rotation after delivery */
    uint8_t refs[MP_IPC_MAX_PORTS]; /* local send or dead-name references */
    uint8_t closed[MP_IPC_MAX_PORTS];
    size_t count; /* high-water mark for simultaneous name slots */
    uint32_t first, issued, limit; /* names monotonically issued, never rebound */
    mp_guestports_events events;
    /* One optional send-only alias to a different guest. These private
     * backlinks are detached before either table can be released. */
    struct mp_guestports *sender, *receiver;
    mp_darwinmsg_name_t remote;
    uint8_t remote_refs, bootstrap;
} mp_guestports;

/* Opt in with a fresh output after guestinit_open. The host must reserve
 * MP_IPC_MAX_PORTS consecutive indices (first + 0x100*i) in this namespace.
 * Keep the task and bus stable until close, before guestinit_close. */
int mp_guestports_open(mp_guestports *p, mp_guestinit *task, uint32_t first);

/* As above, but reserve limit distinct names first + 0x100*i. Enables
 * repeated service resets without recycling names. Only MP_IPC_MAX_PORTS
 * simultaneous entries can exist, including sets and retained dead names. */
int mp_guestports_open_range(mp_guestports *p, mp_guestinit *task,
                             uint32_t first, uint32_t limit);
void mp_guestports_close(mp_guestports *p);

/* Reserve one private app-only descriptor >=3, before issuing guest calls.
 * The guest still has to call kqueue(). No host descriptor is used. */
int mp_guestports_enable_events(mp_guestports *p, uint32_t fd);

/* Trusted scheduler only, never a guest operation. Both tables must be
 * live at stable addresses on the same private bus. The host chooses an
 * already-issued local service and reserves a previously unused alias in
 * the client task, outside all its allocation ranges. One outbound alias
 * ever per client; one inbound link at a time per service table. Serially
 * close each table on task termination before releasing either task. */
int mp_guestports_bind_send(mp_guestports *client, uint32_t alias,
                            mp_guestports *service, uint32_t receive_name);

/* Trusted scheduler only. Install TASK_BOOTSTRAP_PORT from an authorized
 * private guest receive endpoint, with the same restrictions as bind_send.
 * No guest-visible right exists until the self task's validated RPC copies
 * one out. The installed right survives dropping guest user references;
 * retiring either endpoint invalidates it. Passing NULL service and both
 * names 0 explicitly models a task with no inherited bootstrap port.
 * The default, without this opt-in, does not handle task special-port RPCs. */
int mp_guestports_inherit_bootstrap(mp_guestports *client, uint32_t alias,
                                    mp_guestports *service, uint32_t receive_name);

/* Dispatch a real SVC stop once. The scheduler supplies caller, not guest
 * registers. Handle only after both startup rights exist. Mach replies
 * change only X0; BSD replies also clear X1 and set/clear carry. An
 * unsupported request does not commit any service effect. */
mp_darwin_result mp_guestports_handle(mp_guestports *p, uint32_t caller,
                                      mp_cpu *cpu, mp_cpu_stop stop,
                                      mp_cpu_access fetch, mp_guestports_span span,
                                      void *ctx, mp_darwin_trap *trap);

#ifdef __cplusplus
}
#endif
#endif
