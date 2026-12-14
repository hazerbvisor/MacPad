#include <stdint.h>
#include <stdlib.h>
#include <string.h>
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

/* A second, independent smoke check. Do not weaken the existing mailbox trace. */
#define STACK_BASE MP_FIXTURE_DATA
#define STACK_TOP (STACK_BASE + UINT64_C(64))
#define CROSS_PAGE (STACK_BASE + MP_MACHO_PAGE_SIZE)
#define NOP 0xd503201fu
#define LDR_X(reg, base, word) (0xf9400000u | ((word) << 10) | ((base) << 5) | (reg))
#define STR_X(reg, base, word) (0xf9000000u | ((word) << 10) | ((base) << 5) | (reg))
#define ADD_X(reg, base, imm) (0x91000000u | ((imm) << 10) | ((base) << 5) | (reg))
#define SUB_X(reg, base, imm) (0xd1000000u | ((imm) << 10) | ((base) << 5) | (reg))

typedef struct {
    mp_guestdata_t memory;
    mp_cpu cpu;
    size_t yields;
    mp_cpu_stop stop;
    int service_fault;
} memory_task;

static int fetch_bytes(void *ctx, uint64_t va, uint8_t *bytes, size_t len) {
    return mp_guestdata_fetch(ctx, va, bytes, len) == MP_GUESTDATA_OK;
}

static int read_bytes(void *ctx, uint64_t va, uint8_t *bytes, size_t len) {
    return mp_guestdata_read(ctx, va, bytes, len) == MP_GUESTDATA_OK;
}

static int write_bytes(void *ctx, uint64_t va, uint8_t *bytes, size_t len) {
    return mp_guestdata_write(ctx, va, bytes, len) == MP_GUESTDATA_OK;
}

static int init_memory_task(memory_task *m, const uint32_t *words, size_t n) {
    task *image = calloc(1, sizeof *image);
    if (!image) return 0;
    mp_guestdata_init(&m->memory);
    const int ok = init_task(image, words, n) &&
        mp_guestdata_add(&m->memory, image->entry, image->code_size,
                         MP_GUESTDATA_RX, image->code) == MP_GUESTDATA_OK &&
        mp_guestdata_add(&m->memory, STACK_BASE, 64, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK;
    m->cpu.pc = image->entry;
    m->cpu.sp = STACK_TOP;
    free(image);
    return ok;
}

static mp_task_state memory_step(void *ctx, uint32_t id) {
    memory_task *m = &((memory_task *)ctx)[id - 1];
    m->stop = mp_cpu_run_mapped(&m->cpu, 1, fetch_bytes, read_bytes, write_bytes, &m->memory);
    switch (m->stop) {
    case MP_CPU_EXIT: return MP_TASK_EXITED;
    case MP_CPU_LIMIT: ++m->yields; return MP_TASK_READY;
    case MP_CPU_SVC:
        /* Dedicated fixture service: validate an exact 8-byte argument before
           reading it or changing guest registers. Not a system-call ABI. */
        m->service_fault = !mp_mailbox_read_guest_u64(read_bytes, &m->memory, m->cpu.x[0], 8, &m->cpu.x[1]);
        return m->service_fault ? MP_TASK_FAULTED : MP_TASK_READY;
    default: return MP_TASK_FAULTED;
    }
}

static int run_memory(memory_task *m) {
    const uint32_t routine[] = {
        0xd51bd042u, MOVZ(2u, 0u), /* MSR TPIDR_EL0, X2, then erase X2. */
        SUB_X(31u, 31u, 16u), STR_X(30u, 31u, 1u), STR_X(0u, 31u, 0u),
        MOVZ(0u, 0u), /* Force the nested load to recover the saved seed. */
        0x94000008u, /* bl +32: enter the nested function */
        LDR_X(30u, 31u, 1u), ADD_X(0u, 31u, 0u), SVC, /* Read the saved value. */
        0xd53bd042u, /* MRS X2, TPIDR_EL0 after yielding across SVC. */
        ADD_X(0u, 1u, 0u), ADD_X(31u, 31u, 16u), RET,
        LDR_X(0u, 31u, 0u), ADD_X(0u, 0u, 7u), STR_X(0u, 31u, 0u), RET
    };
    const uint32_t cross_page[] = {STR_X(0u, 1u, 0u), RET};
    const uint32_t unmapped[] = {NOP};
    const uint32_t bad_service[] = {SVC, RET};
    const uint8_t pattern[4] = {0x81, 0x5c, 0x72, 0xa0};
    if (!init_memory_task(&m[0], routine, sizeof routine / sizeof *routine) ||
        !init_memory_task(&m[1], routine, sizeof routine / sizeof *routine) ||
        !init_memory_task(&m[2], cross_page, sizeof cross_page / sizeof *cross_page) ||
        !init_memory_task(&m[3], unmapped, sizeof unmapped / sizeof *unmapped) ||
        !init_memory_task(&m[4], bad_service, sizeof bad_service / sizeof *bad_service) ||
        mp_guestdata_add(&m[2].memory, CROSS_PAGE - 4, 4, MP_GUESTDATA_RW, pattern) != MP_GUESTDATA_OK ||
        mp_guestdata_add(&m[2].memory, CROSS_PAGE, 4, MP_GUESTDATA_RO, pattern) != MP_GUESTDATA_OK)
        return 1;

    m[0].cpu.x[0] = 9;
    m[1].cpu.x[0] = 42;
    m[0].cpu.x[2] = UINT64_C(0xa1234fed65432101);
    m[1].cpu.x[2] = UINT64_C(0xb1234fed65432102);
    m[2].cpu.x[0] = UINT64_C(0x1122334455667788);
    m[2].cpu.x[1] = CROSS_PAGE - 4;
    m[4].cpu.x[0] = STACK_TOP - 4; /* Starts inside the stack, ends outside it. */
    m[4].cpu.x[1] = UINT64_C(0x1234567890abcdef);
    mp_scheduler sched;
    mp_sched_init(&sched);
    for (uint32_t id = 1; id <= 5; ++id)
        if (mp_sched_add(&sched, id) != MP_SCHED_OK) return 2;
    mp_sched_result result = mp_sched_run(&sched, 48, memory_step, m);
    if (result.status != MP_SCHED_DONE || result.faults != 3 || result.ticks != 40) return 3;

    for (uint32_t id = 1; id <= 2; ++id) {
        const uint8_t expected = id == 1 ? 16 : 49;
        const uint8_t expected_stack[8] = {expected};
        uint8_t stack[8];
        memory_task *t = &m[id - 1];
        if (mp_sched_state(&sched, id) != MP_TASK_EXITED ||
            t->cpu.x[0] != expected || t->cpu.sp != STACK_TOP ||
            t->cpu.x[30] != 0 || t->cpu.x[1] != expected || t->yields != 16 ||
            t->cpu.x[2] != (id == 1 ? UINT64_C(0xa1234fed65432101) : UINT64_C(0xb1234fed65432102)) ||
            !read_bytes(&t->memory, STACK_TOP - 16, stack, sizeof stack) ||
            memcmp(stack, expected_stack, sizeof stack) != 0)
            return 4;
    }

    for (uint32_t id = 3; id <= 5; ++id)
        if (mp_sched_state(&sched, id) != MP_TASK_FAULTED) return 5;
    if (m[2].stop != MP_CPU_FAULT || m[2].cpu.pc != MP_FIXTURE_ENTRY ||
        m[3].stop != MP_CPU_FAULT || m[3].cpu.pc != MP_FIXTURE_ENTRY + 4 ||
        !m[4].service_fault || m[4].cpu.x[1] != UINT64_C(0x1234567890abcdef))
        return 6;
    for (uint64_t va = CROSS_PAGE - 4; va <= CROSS_PAGE; va += 4) {
        uint8_t bytes[4];
        if (!read_bytes(&m[2].memory, va, bytes, sizeof bytes) ||
            memcmp(bytes, pattern, sizeof bytes) != 0)
            return 7;
    }
    return 0;
}

/* Two virtual threads, one guest mapping. Each thread must recover its
 * own slot from TPIDRRO_EL0 after the peer runs, then again after RET.
 * The SVC is a fixture yield, not a Darwin call or a host thread switch. */
typedef struct {
    mp_guestdata_t *memory;
    mp_cpu cpu[2];
} thread_pair;

static mp_task_state thread_step(void *ctx, uint32_t id) {
    thread_pair *p = ctx;
    if (id < 1 || id > 2) return MP_TASK_FAULTED;
    mp_cpu *cpu = &p->cpu[id - 1];
    switch (mp_cpu_run_mapped(cpu, 16, fetch_bytes, read_bytes, write_bytes, p->memory)) {
    case MP_CPU_SVC: return MP_TASK_READY;
    case MP_CPU_EXIT: return MP_TASK_EXITED;
    default: return MP_TASK_FAULTED;
    }
}

static int run_thread_data(memory_task *image) {
    const uint32_t routine[] = {
        0xa9bf7be0u, /* stp x0,x30,[sp,#-16]! */
        0x94000005u, /* bl worker */
        0xa8c17be4u, /* ldp x4,x30,[sp],#16 */
        0xd53bd063u, /* mrs x3,tpidrro_el0 */
        LDR_X(0u, 3u, 1u), RET,
        0xd53bd062u, /* worker: mrs x2,tpidrro_el0 */
        STR_X(0u, 2u, 1u), MOVZ(2u, 0u), MOVZ(0u, 0u), SVC,
        0xd53bd062u, /* mrs x2,tpidrro_el0 */
        LDR_X(1u, 2u, 1u), ADD_X(1u, 1u, 1u), STR_X(1u, 2u, 1u), RET
    };
    const uint64_t seed[] = {UINT64_C(0x123456789abcdef0), UINT64_C(0x87654321ffffffff)};
    const uint64_t base[] = {STACK_BASE + 128, STACK_BASE + 160};
    const uint64_t top[] = {STACK_TOP, STACK_TOP + 64};
    thread_pair pair = {.memory = &image->memory};
    if (!init_memory_task(image, routine, sizeof routine / sizeof *routine) ||
        mp_guestdata_add(pair.memory, STACK_TOP, 64, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK)
        return 8;
    mp_scheduler sched;
    mp_sched_init(&sched);
    for (uint32_t i = 0; i < 2; ++i) {
        if (mp_guestdata_add(pair.memory, base[i], 16, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK ||
            mp_sched_add(&sched, i + 1) != MP_SCHED_OK) return 8;
        pair.cpu[i] = (mp_cpu){.pc = image->cpu.pc, .sp = top[i], .x = {seed[i]},
                               .tpidrro_el0 = base[i], .tpidr_el0 = i + 1};
    }
    for (unsigned resumed = 0; resumed <= 1; ++resumed) {
        mp_sched_result result = mp_sched_run(&sched, 2, thread_step, &pair);
        if (result.status != (resumed ? MP_SCHED_DONE : MP_SCHED_BUDGET) ||
            result.ticks != 2 || result.faults) return 9;
        for (uint32_t i = 0; i < 2; ++i) {
            const mp_cpu *cpu = &pair.cpu[i];
            uint8_t slot[16], expected[16] = {0};
            for (unsigned j = 0; j < 8; ++j)
                expected[8 + j] = (uint8_t)((seed[i] + resumed) >> (j * 8));
            if (mp_sched_state(&sched, i + 1) != (resumed ? MP_TASK_EXITED : MP_TASK_READY) ||
                cpu->tpidrro_el0 != base[i] || cpu->tpidr_el0 != i + 1 ||
                !read_bytes(pair.memory, base[i], slot, sizeof slot) ||
                memcmp(slot, expected, sizeof slot)) return 10;
            if (!resumed) {
                if (cpu->pc != image->cpu.pc + 44 || cpu->sp != top[i] - 16 ||
                    cpu->x[0] || cpu->x[2] || cpu->x[30] != image->cpu.pc + 8)
                    return 11;
            } else if (cpu->pc != image->cpu.pc + 20 || cpu->sp != top[i] || cpu->x[30] ||
                       cpu->x[0] != seed[i] + 1 || cpu->x[2] != base[i] ||
                       cpu->x[3] != base[i] || cpu->x[4] != seed[i]) return 12;
        }
    }
    return 0;
}

int mp_guest_memory_smoke(void) {
    memory_task *tasks = calloc(5, sizeof *tasks);
    if (!tasks) return 1;
    int rc = run_memory(tasks);
    if (!rc) rc = run_thread_data(&tasks[0]);
    free(tasks);
    return rc;
}
