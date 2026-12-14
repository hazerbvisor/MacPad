#include "../../guestports/mp_guestports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(t) do { if (!(t)) { \
    fprintf(stderr,"service lifecycle: line %d: %s\n", __LINE__, #t); exit(1); \
} } while (0)

enum { TASK = 1, KERNEL = 91, SELF = 0x1003, REPLY = 0x1103, BUFFER = 0x3000 };
typedef struct {
    mp_ipc_t bus;
    mp_guestinit task;
    mp_guestports ports;
    uint8_t bytes[64];
} fixture;

static int code(void *ctx, uint64_t a, uint8_t *dst, size_t n) {
    static const uint8_t insn[] = {1,16,0,212}; /* svc #0x80 */
    (void)ctx;
    if (a != 0x1000 || n != sizeof insn) return 0;
    memcpy(dst, insn, n);
    return 1;
}

static uint8_t *window(void *ctx, uint64_t a, size_t n, int write) {
    fixture *f = ctx;
    (void)write;
    return a == BUFFER && n <= sizeof f->bytes ? f->bytes : NULL;
}

/* Use the real interpreter stop, including on refusals. A rejected Mach
 * call may report a trap but must not change guest state, rights or bytes. */
static uint64_t trap5(fixture *f, uint64_t sel, uint64_t x0, uint64_t x1,
                      uint64_t x2, uint64_t x3, uint64_t x4) {
    mp_cpu c = {.pc=0x1000, .nzcv=0xf0000000, .x={x0,x1,x2,x3,x4,[16]=sel}};
    mp_darwin_trap trap;
    mp_cpu_stop stop = mp_cpu_run_mapped(&c, 1, code, NULL, NULL, NULL);
    CHECK(stop == MP_CPU_SVC);
    mp_cpu before;
    fixture saved;
    memcpy(&before, &c, sizeof c);
    memcpy(&saved, f, sizeof saved);
    mp_darwin_result rc = mp_guestports_handle(&f->ports, TASK, &c, stop, code, window, f, &trap);
    CHECK(trap.raw_x16 == sel && trap.pc == 0x1000);
    if (rc == MP_DARWIN_UNSUPPORTED) {
        CHECK(!memcmp(f, &saved, sizeof saved) && !memcmp(&before, &c, sizeof c));
        return UINT64_MAX;
    }
    CHECK(rc == MP_DARWIN_RESUME);
    if (sel == MP_GUESTPORTS_KQUEUE) before.nzcv &= ~UINT32_C(0x20000000);
    before.x[0] = c.x[0];
    CHECK(!memcmp(&before, &c, sizeof c));
    return c.x[0];
}

static uint64_t call(fixture *f, uint64_t sel, uint64_t target, uint64_t name,
                     uint64_t right, uint64_t delta) {
    return trap5(f, sel, target, name, right, delta, 0);
}

#define DROP(n) call(&f, MP_GUESTPORTS_DEALLOC, SELF, n, 0, 0)
#define END(n) call(&f, MP_GUESTPORTS_MOD_REFS, SELF, n, 1, UINT64_MAX)
#define REF(n,how) call(&f, MP_GUESTPORTS_INSERT, SELF, n, n, how)
#define NEW() call(&f, MP_GUESTPORTS_ALLOCATE, SELF, 1, BUFFER, 0)

void mp_test_lifecycle(void) {
    fixture f = {0};
    mp_guestports *p = &f.ports;
    CHECK(mp_guestinit_open(&f.task, &f.bus, KERNEL, TASK, SELF, REPLY, 14));
    for (int self = 1; self >= 0; --self) {
        mp_cpu c = {.pc=0x1000, .x={[16]=self ? MP_GUESTINIT_TASK_SELF : MP_GUESTINIT_REPLY_PORT}};
        mp_darwin_trap trap;
        mp_cpu_stop stop = mp_cpu_run_mapped(&c, 1, code, NULL, NULL, NULL);
        CHECK(mp_guestinit_handle(&f.task, TASK, &c, stop, code, NULL, &trap) == MP_DARWIN_RESUME);
        CHECK(c.x[0] == (self ? SELF : REPLY));
    }
    const uint32_t base = UINT32_C(0xfffff0fe); /* last name 0xfffffffe */
    CHECK(!mp_guestports_open_range(p, &f.task, base, 0));
    CHECK(!mp_guestports_open_range(p, &f.task, base, 17));
    CHECK(!mp_guestports_open_range(p, &f.task, base+1, 16));
    CHECK(!mp_guestports_open_range(p, &f.task, 0x103, 16)); /* late self collision */
    CHECK(mp_guestports_open_range(p, &f.task, base, 16));
    CHECK(!NEW() && p->names[0].name == base && !REF(base,20));
    uint32_t port = p->names[0].port;
    CHECK(!DROP(0) && !DROP(UINT32_MAX) && END(0)==15 && END(UINT32_MAX)==15);
    CHECK(END(SELF)==UINT64_MAX && DROP(REPLY)==UINT64_MAX);
    CHECK(call(&f, MP_GUESTPORTS_DEALLOC, REPLY, base, 0, 0)==UINT64_MAX);
    CHECK(call(&f, MP_GUESTPORTS_MOD_REFS, SELF, base, 0, UINT64_MAX)==UINT64_MAX);
    CHECK(call(&f, MP_GUESTPORTS_MOD_REFS, SELF, base, 1, 0x1ffffffffULL)==UINT64_MAX);
    CHECK(call(&f, (uint32_t)MP_GUESTPORTS_MOD_REFS, SELF, base, 1, UINT64_MAX)==UINT64_MAX);
    CHECK(END((UINT64_C(1)<<32) | base)==UINT64_MAX);
    CHECK(mp_ipc_revoke_send(&f.bus, KERNEL, f.task.self.port, TASK)==MP_IPC_OK);
    CHECK(DROP(base)==UINT64_MAX && END(base)==UINT64_MAX);
    CHECK(mp_ipc_grant_send(&f.bus, KERNEL, f.task.self.port, TASK)==MP_IPC_OK);
    CHECK(mp_ipc_revoke_send(&f.bus, TASK, port, TASK)==MP_IPC_OK);
    CHECK(REF(base,19)==UINT64_MAX && REF(base,20)==UINT64_MAX &&
          DROP(base)==UINT64_MAX && END(base)==UINT64_MAX);
    CHECK(mp_ipc_grant_send(&f.bus, TASK, port, TASK)==MP_IPC_OK);
    for (unsigned i=1; i<UINT8_MAX; ++i) CHECK(!REF(base,19));
    CHECK(REF(base,19)==UINT64_MAX && REF(base,20)==UINT64_MAX);
    for (unsigned i=0; i<UINT8_MAX; ++i) CHECK(!DROP(base));
    CHECK(DROP(base)==17 && REF(base,19)==UINT64_MAX &&
          mp_ipc_check_send(&f.bus, TASK, port, TASK)==MP_IPC_DENIED &&
          mp_ipc_receive_ready(&f.bus, TASK, port)==MP_IPC_EMPTY);
    CHECK(!REF(base,20) && !REF(base,20) && !END(base));
    CHECK(END(base)==17 && !DROP(base) && p->refs[0]==1 && p->closed[0]);
    /* A tombstone, like a set, has no bus ID. It must not be usable as a set. */
    CHECK(mp_guestports_enable_events(p, 7));
    CHECK(call(&f, MP_GUESTPORTS_KQUEUE, 0, 0, 0, 0)==7);
    memset(f.bytes, 0, sizeof f.bytes);
    for (unsigned i=0; i<4; ++i) f.bytes[i]=(uint8_t)(base >> (8*i));
    f.bytes[8]=0xf8; f.bytes[9]=0xff; f.bytes[10]=0x61; /* EVFILT_MACHPORT + ADD/CLEAR/RECEIPT */
    CHECK(trap5(&f, MP_GUESTPORTS_KEVENT, 7, BUFFER, 1, BUFFER, 1)==UINT64_MAX);
    /* Retained dead names occupy slots but no bus ports. */
    for (unsigned i=1; i<MP_IPC_MAX_PORTS; ++i) {
        uint32_t name = base + 0x100u*i;
        CHECK(!NEW() && !REF(name,20));
        CHECK(call(&f, MP_GUESTPORTS_MOVE, SELF, name, base, 0)==17 && !p->member_of[i]);
        CHECK(!END(name));
    }
    CHECK(NEW()==3 && p->issued==MP_IPC_MAX_PORTS);
    CHECK(!DROP(base) && DROP(base)==15 && !NEW() && p->names[0].name!=base);
    CHECK(DROP(base)==15 && END(base)==15 && REF(base,20)==UINT64_MAX);
    CHECK(mp_ipc_receive_ready(&f.bus, TASK, p->names[0].port)==MP_IPC_EMPTY);
    while (p->issued < p->limit) {
        CHECK(!END(p->names[0].name));
        CHECK(call(&f, MP_GUESTPORTS_ALLOCATE, SELF, 1, BUFFER+4, 0)==UINT64_MAX);
        CHECK(!NEW());
    }
    CHECK(p->names[0].name==UINT32_MAX-1 && !END(UINT32_MAX-1) && NEW()==3);
    mp_guestports_close(p);
    mp_guestinit_close(&f.task);
    for (int i=0; i<MP_IPC_MAX_PORTS; ++i) CHECK(!f.bus.ports[i].id);
}
