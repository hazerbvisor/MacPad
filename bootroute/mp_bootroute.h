#ifndef MACPAD_MP_BOOTROUTE_H
#define MACPAD_MP_BOOTROUTE_H

#include "../bootsvc/mp_bootsvc.h"
#ifdef MP_BOOTROUTE_CACHE_TEST
#include "../cacherequest/mp_cacherequest.h"
#endif
#include "../clockpage/mp_clockpage.h"
#include "../darwinfiles/mp_darwinfiles.h"
#include "../guestargs/mp_entry.h"
#include "../guestinit/mp_guestinit.h"
#include "../guestports/mp_guestports.h"
#include "../guestprotect/mp_guestprotect.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    mp_image *loader, *app;     /* Fresh bootstrap loader, sealed import-free app. */
    uint8_t *stack;
    size_t stack_size;
    uint64_t stack_base, sp;
    mp_ipc_t *bus;
    uint32_t kernel, pid, self_name, reply_name;
    /* Both zero = unknown. Otherwise reserve a page-aligned EMPTY guest
     * region. No backing cache bytes or address are supplied to the guest. */
    uint64_t empty_base, empty_size;
    uint64_t absolute, sleep;
    /* Optional immutable guest files, only for loader SVCs after an empty
     * shared-region result. All zero disables the service. Never host paths. */
    const char *file_directory;
    const mp_guestfs_file_t *files;
    size_t file_count;
#ifdef MP_BOOTROUTE_CACHE_TEST
    /* Only the linked synthetic cache test opts in. Compile all TUs alike. */
    const mp_cachemap_pin *cache_pin;
    /* Optional nonreturning fixture: independently assembled disk loader,
     * exact bytes, stable and disjoint for the whole run. Requires a
     * configured pinned map. Leave zero for the original call/return. */
    mp_cachemeta_file restart_reference;
    /* Separately pinned import-free app; if present, keep the private
     * snapshot readable (never writable/executable) until that app stops.
     * Requires restart_reference. No effect on ordinary call/return. */
    mp_cachemeta_file view_reference;
#endif
} mp_bootroute_config;

typedef enum {
    MP_ROUTE_LIMIT, MP_ROUTE_RESUME, MP_ROUTE_HANDOFF, /* resumable events */
#ifdef MP_BOOTROUTE_CACHE_TEST
    MP_ROUTE_CACHE_CALL, MP_ROUTE_CACHE_RETURN, MP_ROUTE_CACHE_RESTART, /* also resumable */
#endif
    MP_ROUTE_EXITED, MP_ROUTE_BAD_SERVICE, MP_ROUTE_UNSUPPORTED_SERVICE,
    MP_ROUTE_BAD_HANDOFF, MP_ROUTE_FAULT, MP_ROUTE_UNSUPPORTED_INSN, MP_ROUTE_RETURN
} mp_route_reason;

typedef enum {
    MP_ROUTE_NONE, MP_ROUTE_FETCH, MP_ROUTE_READ, MP_ROUTE_WRITE, MP_ROUTE_COPYOUT
} mp_route_access;

typedef struct {
    mp_route_reason reason;
    int app;                   /* Origin; handoff still belongs to loader. */
    uint64_t pc;               /* SVC instruction, offending PC, or next PC at limit. */
    uint64_t selector;         /* Full X16 for every SVC, even if rejected before decode. */
    mp_route_access denied;
    uint64_t address;          /* Guest-only; meaningful only if denied != NONE. */
    size_t size;
    mp_darwin_trap trap;       /* Decoded for a valid SVC, including unsupported. */
} mp_bootroute_event;

/* One stable, serialized session. All fields for observation only. */
typedef struct {
    mp_bootroute_config config;
    mp_cpu cpu;
    mp_guestprotect protection;
    mp_guestinit ports;
    /* Optional app-only local queues. Enable via mp_guestports_open on
     * &r->endpoints and &r->ports after opening the route, before running. */
    mp_guestports endpoints;
    mp_clockpage_t page;
    mp_bootsvc_t services;
    mp_darwin_guest process;
    mp_darwinfiles files;
    int cache_miss;
#ifdef MP_BOOTROUTE_CACHE_TEST
    struct {
        mp_cachemap *map;
        mp_cachemap_info info;
        enum { MP_CACHE_EMPTY, MP_CACHE_READY, MP_CACHE_ACTIVE, MP_CACHE_RETURNED,
               MP_CACHE_RESTARTED } phase;
        uint64_t from, link, sp;
        uint32_t word;
    } cache;
#endif
    mp_bootroute_event event;
    int entered, stopped;
} mp_bootroute;

/* Use a fresh output and disjoint, stable host storage. All mapped bytes,
 * images, file names and bytes, task IDs, stack and bus remain borrowed
 * until close. Reserve the guest names in this task. Never copy or remap
 * a live session. */
int mp_bootroute_open(mp_bootroute *r, const mp_bootroute_config *config);
void mp_bootroute_close(mp_bootroute *r);

/* Run up to the next event with this instruction ceiling. A NULL backend is
 * the interpreter. An optional trusted backend has the mp_cpu_backend contract.
 * Consume each returned event before calling again. A terminal stop is sticky:
 * the first error or guest exit survives all retries. NULL on invalid API use. */
const mp_bootroute_event *mp_bootroute_next(mp_bootroute *r, size_t budget,
                                             mp_cpu_backend backend, void *context);

#ifdef __cplusplus
}
#endif
#endif
