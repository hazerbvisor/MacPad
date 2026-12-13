/* Original, bounded guest startup fixture. Not launchd, Mach, or a host VFS. */
#include "mp_cpu.h"
#include "mp_guestdata.h"
#include "mp_guestfs.h"
#include "mp_guestfault.h"
#include "mp_guestcall.h"
#include "mp_ipc.h"
#include "mp_scheduler.h"
#include "mp_services.h"
#include "mp_surface.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SERVER = 1, CLIENT = 2, REG = 1, RECV, CONFIG, LOOKUP, SEND, PRESENT };
enum { CODE = 0x1000, PATH = 0x2000, DATA = 0x3000, CAP = 64 };
#define MOVZ(r, imm) (0xd2800000u | ((unsigned)(imm) << 5) | (r))
#define MOV(r, source) (0xaa0003e0u | ((source) << 16) | (r))
#define SVC 0xd4001001u
#define RET 0xd65f03c0u

static const char path[] = "/config";
static const char absent_path[] = "/other";
static const char service[] = "org.macpad.probe";
static const char wrong_name[] = "org.macpad.absent";
static const uint8_t payload = 42;

typedef struct {
    mp_guestdata_t mem;
    mp_cpu cpu;
    size_t code_size;
    int pending;
} guest;

typedef struct {
    guest guest[2];
    mp_scheduler scheduler;
    mp_ipc_t ipc;
    mp_guestfs_t fs;
    mp_services_t services;
    mp_surface *surface;
    mp_guestfault_t faults;
    uint32_t endpoint;
    unsigned blocked, delivered, denied;
} probe;

static int fetch(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_fetch(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int copy_from_guest(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_read(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int copy_to_guest(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_write(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int setup(guest *g, const uint32_t *ops, size_t n) {
    uint8_t code[CAP];
    if (!n || n > sizeof code / 4) return 0;
    for (size_t i = 0; i < n; ++i)
        for (unsigned j = 0; j < 4; ++j)
            code[4 * i + j] = (uint8_t)(ops[i] >> (8 * j));
    mp_guestdata_init(&g->mem);
    g->cpu.pc = CODE;
    g->code_size = 4 * n;
    return mp_guestdata_add(&g->mem, CODE, 4 * n, MP_GUESTDATA_RX, code) == MP_GUESTDATA_OK &&
           mp_guestdata_add(&g->mem, PATH, sizeof path - 1, MP_GUESTDATA_RO, path) == MP_GUESTDATA_OK &&
           mp_guestdata_add(&g->mem, DATA, CAP, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK;
}

static mp_task_state step(void *opaque, uint32_t id) {
    probe *p = opaque;
    if (id != SERVER && id != CLIENT) return MP_TASK_FAULTED;
    guest *g = &p->guest[id - 1];
    if (!g->pending) {
        const mp_cpu_stop stop = mp_cpu_run_mapped(&g->cpu, 16, fetch, copy_from_guest, copy_to_guest, &g->mem);
        if (stop == MP_CPU_EXIT) return MP_TASK_EXITED;
        if (stop == MP_CPU_LIMIT) return MP_TASK_READY;
        if (stop != MP_CPU_SVC) {
            (void)mp_guestfault_record(&p->faults, id, CODE, g->code_size, g->cpu.pc,
                                      MP_GUESTFAULT_STOP, 0, (unsigned)stop);
            return MP_TASK_FAULTED;
        }
    }
    uint64_t *x = g->cpu.x;
    switch (x[16]) {
    case REG:
        if (id != SERVER || p->endpoint ||
            mp_services_register(&p->services, SERVER, CLIENT, service, sizeof service - 1,
                                 1, &p->endpoint) != MP_IPC_OK)
            return MP_TASK_FAULTED;
        x[0] = p->endpoint;
        return MP_TASK_READY;
    case RECV: {
        if (id != SERVER || x[0] != p->endpoint || !p->endpoint) return MP_TASK_FAULTED;
        uint8_t value = 0;
        uint32_t sender = 0;
        size_t size = 0;
        const mp_ipc_status_t st = mp_ipc_receive(&p->ipc, SERVER, p->endpoint,
                                                   &value, 1, &size, &sender);
        if (st == MP_IPC_EMPTY) {
            ++p->blocked;
            g->pending = 1;
            return MP_TASK_BLOCKED;
        }
        g->pending = 0;
        if (st != MP_IPC_OK || size != 1 || sender != CLIENT || value != payload)
            return MP_TASK_FAULTED;
        x[0] = value;
        ++p->delivered;
        return MP_TASK_READY;
    }
    case CONFIG: {
        if (id != CLIENT) return MP_TASK_FAULTED;
        const mp_guestcall_status_t status =
            mp_guestcall_dispatch(&p->fs, &g->mem, id, MP_GUESTCALL_CONFIG, x);
        if (status == MP_GUESTCALL_OK) return MP_TASK_READY;
        if (mp_guestfault_record(&p->faults, id, CODE, g->code_size, g->cpu.pc - 4,
                                 MP_GUESTFAULT_SERVICE, CONFIG, (unsigned)status) == MP_GUESTFAULT_OK)
            ++p->denied;
        return MP_TASK_FAULTED;
    }
    case LOOKUP: {
        char name[CAP];
        uint32_t port;
        if (id != CLIENT || !x[1] || x[1] > sizeof name ||
            !copy_from_guest(&g->mem, x[0], (uint8_t *)name, (size_t)x[1]))
            return MP_TASK_FAULTED;
        const mp_ipc_status_t st = mp_services_lookup(&p->services, CLIENT, name, (size_t)x[1], &port);
        if (st != MP_IPC_OK) {
            if (mp_guestfault_record(&p->faults, id, CODE, g->code_size, g->cpu.pc - 4,
                                     MP_GUESTFAULT_SERVICE, LOOKUP, (unsigned)st) != MP_GUESTFAULT_OK)
                return MP_TASK_FAULTED;
            ++p->denied;
            return MP_TASK_FAULTED;
        }
        x[0] = port;
        return MP_TASK_READY;
    }
    case SEND: {
        const uint8_t value = (uint8_t)x[1];
        if (id != CLIENT || !p->endpoint || x[0] != p->endpoint || x[1] > UINT8_MAX ||
            mp_ipc_send(&p->ipc, CLIENT, p->endpoint, &value, 1) != MP_IPC_OK)
            return MP_TASK_FAULTED;
        if (mp_sched_state(&p->scheduler, SERVER) == MP_TASK_BLOCKED &&
            mp_sched_wake(&p->scheduler, SERVER) != MP_SCHED_OK)
            return MP_TASK_FAULTED;
        return MP_TASK_READY;
    }
    case PRESENT:
        if (id != SERVER || p->delivered != 1 ||
            mp_surface_submit(p->surface, mp_surface_generation(p->surface), 1,
                              MP_SURFACE_RGBA8, x[1], 4, copy_from_guest, &g->mem) != MP_SURFACE_OK)
            return MP_TASK_FAULTED;
        return MP_TASK_READY;
    default: return MP_TASK_FAULTED;
    }
}

static int run(int bad) {
    const uint32_t server[] = {
        MOVZ(16u, REG), SVC, MOVZ(16u, RECV), SVC,
        MOVZ(1u, DATA), 0x52bfe002u, 0x2a020004u, 0xb9000024u,
        /* w2=alpha mask; orr w4,w0,w2; str w4,[x1]. */
        MOVZ(16u, PRESENT), SVC, RET
    };
    const uint32_t client[] = {
        MOVZ(0u, PATH), MOVZ(1u, sizeof path - 1), MOVZ(2u, DATA), MOVZ(3u, CAP),
        MOVZ(16u, CONFIG), SVC, MOV(1u, 0u), MOVZ(0u, DATA), MOVZ(16u, LOOKUP),
        SVC, MOVZ(1u, 42u), MOVZ(16u, SEND), SVC, RET
    };
    const mp_guestfs_file_t file = {
        CLIENT, bad == 2 ? absent_path : path, (const uint8_t *)(bad == 1 ? wrong_name : service),
        bad == 1 ? sizeof wrong_name - 1 : sizeof service - 1
    };
    probe *p = calloc(1, sizeof *p);
    if (!p) return 0;
    int ok = 0;
    mp_guestfault_init(&p->faults);
    mp_sched_init(&p->scheduler);
    mp_ipc_init(&p->ipc);
    p->surface = mp_surface_create(1, 1);
    if (!p->surface || mp_services_init(&p->services, &p->ipc, &p->scheduler) != MP_IPC_OK ||
        mp_guestfs_init(&p->fs, &file, 1) != MP_GUESTFS_OK ||
        !setup(&p->guest[0], server, sizeof server / sizeof *server) ||
        !setup(&p->guest[1], client, sizeof client / sizeof *client) ||
        mp_sched_add(&p->scheduler, SERVER) != MP_SCHED_OK ||
        mp_sched_add(&p->scheduler, CLIENT) != MP_SCHED_OK)
        goto done;

    mp_sched_result result = mp_sched_run(&p->scheduler, 32, step, p);
    uint32_t retired = 0;
    size_t retired_length = 0;
    if (mp_guestfs_task_exit(&p->fs, CLIENT) != MP_GUESTFS_OK ||
        mp_guestfs_open(&p->fs, CLIENT, path, sizeof path - 1, &retired, &retired_length) != MP_GUESTFS_NOT_FOUND ||
        mp_services_expire(&p->services) != MP_IPC_OK || p->blocked != 1 || !p->endpoint ||
        mp_ipc_send(&p->ipc, CLIENT, p->endpoint, &payload, 1) != MP_IPC_NO_PORT)
        goto done;
    ok = bad
        ? result.status == MP_SCHED_WAITING && result.faults == 1 &&
          p->denied == 1 && !p->delivered && mp_sched_state(&p->scheduler, CLIENT) == MP_TASK_FAULTED
        : result.status == MP_SCHED_DONE && result.faults == 0 && !p->denied && p->delivered == 1 &&
          p->guest[0].cpu.x[0] == payload;
    if (ok) {
        mp_guestfault_entry_t fault;
        const int found = mp_guestfault_get(&p->faults, CLIENT, &fault) == MP_GUESTFAULT_OK;
        if (!!bad != found || (found && (fault.task != CLIENT ||
            fault.pc_offset != (bad == 2 ? 20u : 36u) || fault.kind != MP_GUESTFAULT_SERVICE ||
            fault.operation != (bad == 2 ? CONFIG : LOOKUP) ||
            fault.code != (unsigned)(bad == 2 ? (int)MP_GUESTCALL_NOT_FOUND : (int)MP_IPC_NO_PORT))))
            ok = 0;
    }
    if (ok) {
        mp_surface_frame frame;
        const mp_surface_status st = mp_surface_acquire(p->surface, &frame);
        if (bad) {
            ok = st == MP_SURFACE_EMPTY;
        } else if (st == MP_SURFACE_OK) {
            const uint8_t expected[] = {payload, 0, 0, 255};
            ok = frame.width == 1 && frame.height == 1 && frame.bytes_per_row == 4 &&
                 frame.id == 1 && memcmp(frame.pixels, expected, sizeof expected) == 0;
            if (mp_surface_release(p->surface, frame.generation, frame.id) != MP_SURFACE_OK)
                ok = 0;
        } else ok = 0;
    }
done:
    if (p->surface && mp_surface_destroy(p->surface) != MP_SURFACE_OK) ok = 0;
    free(p);
    return ok;
}

int main(void) {
    if (!run(0) || !run(1) || !run(2)) {
        fputs("FAIL: bounded two-task startup probe\n", stderr);
        return 1;
    }
    puts("PASS: one guest read its config, found a named service, woke its peer and produced a checked pixel");
    puts("PASS: missing config or unknown service recorded at its guest instruction, no frame presented; stale port rejected after task exit or fault");
    return 0;
}
