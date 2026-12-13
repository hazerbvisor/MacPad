#include <stdint.h>
#include <stdlib.h>
#include "mp_demo.h"
#include "mp_cpu.h"
#include "mp_fixture.h"
#include "mp_guestdata.h"
#include "mp_ipc.h"
#include "mp_mailbox.h"
#include "mp_macho.h"
#include "mp_scheduler.h"
#include "mp_trace.h"

#define MOVZ(reg, imm) (0xd2800000u | ((imm) << 5) | (reg))
#define MOVK_X0_HI(imm) (0xf2a00000u | ((imm) << 5))
#define SVC 0xd4001001u
#define RET 0xd65f03c0u
#define SEND MP_MAILBOX_SEND
#define RECEIVE MP_MAILBOX_RECEIVE
#define PING UINT64_C(0x676e6970)
#define PONG UINT64_C(0x676e6f70)

typedef struct {
    uint8_t fixture[MP_FIXTURE_CAPACITY];
    const uint8_t *code;
    size_t code_size;
    uint64_t entry;
    mp_cpu cpu;
    mp_guestdata_t receipt;
    int pending;
} task;

typedef struct {
    task guest[2];
    uint32_t inbox[2];
    mp_ipc_t bus;
    mp_scheduler sched;
    mp_trace_t trace;
    unsigned blocks;
    unsigned receives;
} session;

static int init_task(task *t, const uint32_t *words, size_t n) {
    const uint8_t seed = 0;
    const size_t length = mp_fixture_build(t->fixture, sizeof t->fixture, words, n, &seed, 1);
    mp_macho_image image;
    if (!length || mp_macho_parse(t->fixture, length, &image) != MP_MACHO_OK)
        return 0;
    for (size_t i = 0; i < image.segment_count; ++i) {
        if (!(image.segments[i].initprot & 4) || image.entry < image.segments[i].vmaddr)
            continue;
        const uint64_t delta = image.entry - image.segments[i].vmaddr;
        const uint64_t f = image.segments[i].fileoff;
        if (f > length || delta > length - f || delta > image.segments[i].filesize ||
            n > (length - f - delta) / 4 || n > (image.segments[i].filesize - delta) / 4)
            continue;
        t->code = t->fixture + f + delta;
        t->code_size = n * 4;
        t->entry = image.entry;
        t->cpu.pc = image.entry;
        return 1;
    }
    return 0;
}

static mp_task_state fault(session *s, uint32_t id, uint32_t code) {
    (void)mp_trace_record(&s->trace, MP_TRACE_FAULT, id, code);
    return MP_TASK_FAULTED;
}

static mp_task_state step(void *context, uint32_t id) {
    session *s = context;
    task *t = &s->guest[id - 1];
    const uint32_t peer = 3 - id;
    (void)mp_trace_record(&s->trace, MP_TRACE_RUN, id, 0);
    if (!t->pending) {
        mp_cpu_stop stop = mp_cpu_run(&t->cpu, t->code, t->code_size, t->entry, 16);
        if (stop == MP_CPU_EXIT) {
            (void)mp_trace_record(&s->trace, MP_TRACE_EXIT, id, 0);
            return MP_TASK_EXITED;
        }
        if (stop == MP_CPU_LIMIT) {
            (void)mp_trace_record(&s->trace, MP_TRACE_YIELD, id, 0);
            return MP_TASK_READY;
        }
        if (stop != MP_CPU_SVC) return fault(s, id, (uint32_t)stop);
    }
    const uint64_t command = t->cpu.x[16];
    if ((command == SEND && t->cpu.x[1] != s->inbox[peer - 1]) ||
        (command == RECEIVE && t->cpu.x[1] != s->inbox[id - 1]))
        return fault(s, id, 100);
    mp_ipc_status_t status = mp_mailbox_dispatch(&s->bus, id, t->cpu.x);
    if (status == MP_IPC_EMPTY && command == RECEIVE) {
        ++s->blocks;
        t->pending = 1;
        (void)mp_trace_record(&s->trace, MP_TRACE_BLOCK, id, s->inbox[id - 1]);
        return MP_TASK_BLOCKED;
    }
    if (status != MP_IPC_OK) return fault(s, id, (uint32_t)status + 200);
    t->pending = 0;
    if (command == SEND) {
        (void)mp_trace_record(&s->trace, MP_TRACE_SEND, id, s->inbox[peer - 1]);
        if (mp_sched_state(&s->sched, peer) == MP_TASK_BLOCKED) {
            if (mp_sched_wake(&s->sched, peer) != MP_SCHED_OK) return fault(s, id, 101);
            (void)mp_trace_record(&s->trace, MP_TRACE_WAKE, peer, 0);
        }
    } else if (command == RECEIVE) {
        const uint64_t payload = t->cpu.x[0];
        if (t->cpu.x[2] != 4 || t->cpu.x[3] != peer || payload != (id == 1 ? PONG : PING) ||
            mp_guestdata_write(&t->receipt, 0, &payload, sizeof payload) != MP_GUESTDATA_OK)
            return fault(s, id, 102);
        ++s->receives;
        (void)mp_trace_record(&s->trace, MP_TRACE_RECEIVE, id, peer);
    } else return fault(s, id, 103);
    return MP_TASK_READY;
}

static int run(session *s) {
    /* Each process has its own register state and fixture at the same guest VA. */
    const uint32_t ping[] = {
        MOVZ(0u, 0x6970u), MOVK_X0_HI(0x676eu), MOVZ(1u, s->inbox[1]), MOVZ(2u, 4u),
        MOVZ(16u, SEND), SVC, MOVZ(1u, s->inbox[0]), MOVZ(2u, 4u), MOVZ(16u, RECEIVE), SVC, RET
    };
    const uint32_t pong[] = {
        MOVZ(1u, s->inbox[1]), MOVZ(2u, 4u), MOVZ(16u, RECEIVE), SVC,
        MOVZ(0u, 0x6f70u), MOVK_X0_HI(0x676eu), MOVZ(1u, s->inbox[0]), MOVZ(2u, 4u),
        MOVZ(16u, SEND), SVC, RET
    };
    if (!init_task(&s->guest[0], ping, sizeof ping / sizeof *ping) ||
        !init_task(&s->guest[1], pong, sizeof pong / sizeof *pong)) return 1;
    for (uint32_t i = 0; i < 2; ++i) {
        mp_guestdata_init(&s->guest[i].receipt);
        if (mp_guestdata_add(&s->guest[i].receipt, 0, sizeof(uint64_t), MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK)
            return 1;
    }
    mp_sched_init(&s->sched);
    /* Schedule receiver first, so success requires an actual block and wake. */
    if (mp_sched_add(&s->sched, 2) != MP_SCHED_OK || mp_sched_add(&s->sched, 1) != MP_SCHED_OK)
        return 1;
    (void)mp_trace_record(&s->trace, MP_TRACE_START, 2, 0);
    (void)mp_trace_record(&s->trace, MP_TRACE_START, 1, 0);
    mp_sched_result result = mp_sched_run(&s->sched, 16, step, s);
    uint64_t receipts[2];
    if (result.status != MP_SCHED_DONE || s->blocks != 2 || s->receives != 2 ||
        mp_sched_state(&s->sched, 1) != MP_TASK_EXITED || mp_sched_state(&s->sched, 2) != MP_TASK_EXITED ||
        mp_guestdata_read(&s->guest[0].receipt, 0, &receipts[0], sizeof(uint64_t)) != MP_GUESTDATA_OK ||
        mp_guestdata_read(&s->guest[1].receipt, 0, &receipts[1], sizeof(uint64_t)) != MP_GUESTDATA_OK)
        return 1;
    return receipts[0] == PONG && receipts[1] == PING ? 0 : 1;
}

int mp_guest_smoke_trace(FILE *output) {
    session *s = calloc(1, sizeof *s);
    if (!s) return 1;
    mp_ipc_init(&s->bus);
    int rc = 1;
    if (mp_ipc_create(&s->bus, 1, 1, &s->inbox[0]) == MP_IPC_OK &&
        mp_ipc_create(&s->bus, 2, 1, &s->inbox[1]) == MP_IPC_OK &&
        s->inbox[0] <= UINT16_MAX && s->inbox[1] <= UINT16_MAX &&
        mp_ipc_grant_send(&s->bus, 1, s->inbox[0], 2) == MP_IPC_OK &&
        mp_ipc_grant_send(&s->bus, 2, s->inbox[1], 1) == MP_IPC_OK)
        rc = run(s);
    if (output && mp_trace_export_jsonl(&s->trace, output) != MP_TRACE_OK) rc = 1;
    free(s);
    return rc;
}

int mp_guest_smoke(void) {
    return mp_guest_smoke_trace(NULL);
}
