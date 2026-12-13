#include "mp_guestnames.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "guestnames:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define KEY(s) (s), (sizeof(s)-1)
enum { OWNER = 10, CLIENT = 20, OTHER = 30, NAME = 0x501 };
static mp_scheduler sched;
static mp_ipc_t bus;
static mp_services_t dir;
static mp_guestnames_t names;
static mp_guestdata_t memory;

static void setup(void) {
    mp_sched_init(&sched);
    CHECK(mp_sched_add(&sched, OWNER) == MP_SCHED_OK);
    CHECK(mp_sched_add(&sched, CLIENT) == MP_SCHED_OK);
    CHECK(mp_sched_add(&sched, OTHER) == MP_SCHED_OK);
    mp_ipc_init(&bus);
    CHECK(mp_services_init(&dir, &bus, &sched) == MP_IPC_OK);
    CHECK(mp_guestnames_init(&names, &dir));
    const uint8_t msg[24] = {19,0,0,0, 24,0,0,0, 1,5,0,0, 0,0,0,0, 0,0,0,0, 7,8,9,10};
    mp_guestdata_init(&memory);
    CHECK(mp_guestdata_add(&memory, 4096, sizeof msg, MP_GUESTDATA_RO, msg) == MP_GUESTDATA_OK);
}

static void expect(uint32_t caller, uint64_t alias, uint64_t tick, mp_names_result_t expected) {
    mp_darwinmsg_name_t out = {99, 100, 101};
    CHECK(mp_guestnames_poll(&names, caller, alias, tick, &out) == expected);
    CHECK(out.task == 99 && out.name == 100 && out.port == 101);
}

static mp_ipc_status_t send_packet(mp_darwinmsg_name_t binding) {
    return mp_darwinmsg_send(&bus, &memory, binding.task, &binding, 4096, 24, 1);
}

static void names_are_not_grants(void) {
    setup();
    uint64_t deadline = 10;
    char key[] = "probe.echo";
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME, KEY(key), &deadline) == MP_IPC_OK);
    key[0] = 'x';
    deadline = 1;
    CHECK(mp_guestnames_reserve(&names, OTHER, NAME, KEY("probe.other"), NULL) == MP_IPC_OK);
    expect(CLIENT, NAME, 5, MP_NAMES_PENDING);
    expect(OTHER, NAME, 5, MP_NAMES_ABSENT);
    expect(OWNER, NAME, 5, MP_NAMES_DENIED);
    expect(CLIENT, NAME, 4, MP_NAMES_INVALID);
    expect(CLIENT, (UINT64_C(1)<<32)+NAME, 5, MP_NAMES_INVALID);

    uint32_t p, q;
    CHECK(mp_services_register(&dir, OWNER, CLIENT, KEY("probe.echo"), 1, &p) == MP_IPC_OK);
    CHECK(mp_services_register(&dir, OWNER, OTHER, KEY("probe.other"), 1, &q) == MP_IPC_OK);
    CHECK(mp_ipc_send(&bus, CLIENT, p, NULL, 0) == MP_IPC_DENIED);
    mp_darwinmsg_name_t a, b;
    CHECK(mp_guestnames_poll(&names, CLIENT, NAME, 9, &a) == MP_NAMES_BOUND);
    CHECK(mp_guestnames_poll(&names, OTHER, NAME, 9, &b) == MP_NAMES_BOUND);
    CHECK(a.task == CLIENT && a.name == NAME && a.port == p);
    CHECK(b.task == OTHER && b.name == NAME && b.port == q && q != p);
    CHECK(send_packet(a) == MP_IPC_OK && send_packet(b) == MP_IPC_OK);
    CHECK(mp_ipc_revoke_send(&bus, OWNER, p, CLIENT) == MP_IPC_OK);
    expect(CLIENT, NAME, 9, MP_NAMES_CONSUMED);
    CHECK(send_packet(a) == MP_IPC_DENIED);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME+1, KEY("probe.echo"), NULL) == MP_IPC_DENIED);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME, KEY("new"), NULL) == MP_IPC_DENIED);

    CHECK(mp_services_close(&dir, OWNER, p) == MP_IPC_OK);
    uint32_t replacement;
    CHECK(mp_services_register(&dir, OWNER, CLIENT, KEY("probe.echo"), 1, &replacement) == MP_IPC_OK);
    CHECK(replacement != p);
    expect(CLIENT, NAME, 10, MP_NAMES_CONSUMED);
    CHECK(send_packet(a) == MP_IPC_NO_PORT);
    CHECK(mp_ipc_send(&bus, CLIENT, replacement, NULL, 0) == MP_IPC_DENIED);
    CHECK(send_packet(b) == MP_IPC_FULL); /* A's close did not affect B. */
}

static mp_task_state block(void *ctx, uint32_t id) {
    (void)ctx;
    (void)id;
    return MP_TASK_BLOCKED;
}

static void virtual_deadline(void) {
    setup();
    const uint64_t deadline = UINT64_MAX;
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME, KEY("probe.echo"), &deadline) == MP_IPC_OK);
    expect(CLIENT, NAME, deadline-2, MP_NAMES_PENDING);
    mp_sched_result r = mp_sched_run(&sched, 8, block, NULL);
    CHECK(r.status == MP_SCHED_WAITING && r.ticks == 3);
    r = mp_sched_run(&sched, 8, block, NULL);
    CHECK(r.status == MP_SCHED_WAITING && r.ticks == 0);
    CHECK(mp_sched_wake(&sched, OWNER) == MP_SCHED_OK);
    uint32_t p;
    CHECK(mp_services_register(&dir, OWNER, CLIENT, KEY("probe.echo"), 1, &p) == MP_IPC_OK);
    expect(CLIENT, NAME, deadline-1, MP_NAMES_DENIED); /* blocked client */
    CHECK(mp_sched_wake(&sched, CLIENT) == MP_SCHED_OK);
    expect(CLIENT, NAME, deadline, MP_NAMES_TIMED_OUT); /* now wins over availability */
    expect(CLIENT, NAME, 0, MP_NAMES_INVALID);
    CHECK(mp_ipc_send(&bus, CLIENT, p, NULL, 0) == MP_IPC_DENIED);
}

static void boundaries(void) {
    setup();
    CHECK(!mp_guestnames_init(NULL, &dir) && !mp_guestnames_init(&names, NULL));
    CHECK(mp_guestnames_reserve(&names, CLIENT, UINT32_MAX, KEY("x"), NULL) == MP_IPC_INVALID);
    CHECK(mp_guestnames_reserve(&names, CLIENT, 0, KEY("x"), NULL) == MP_IPC_INVALID);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME, "x", SIZE_MAX, NULL) == MP_IPC_INVALID);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME, KEY("a\0b"), NULL) == MP_IPC_OK);
    expect(CLIENT, NAME, 0, MP_NAMES_INVALID);
    uint32_t p;
    CHECK(mp_services_register(&dir, OWNER, OTHER, KEY("other"), 1, &p) == MP_IPC_OK);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME+1, KEY("other"), NULL) == MP_IPC_OK);
    expect(CLIENT, NAME+1, 0, MP_NAMES_DENIED);
    CHECK(mp_ipc_send(&bus, CLIENT, p, NULL, 0) == MP_IPC_DENIED);
    const uint64_t zero = 0;
    CHECK(mp_guestnames_reserve(&names, OTHER, NAME+1, KEY("other"), &zero) == MP_IPC_OK);
    expect(OTHER, NAME+1, 0, MP_NAMES_TIMED_OUT);
    CHECK(mp_ipc_send(&bus, OTHER, p, NULL, 0) == MP_IPC_DENIED);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME+2, KEY("third"), NULL) == MP_IPC_OK);
    CHECK(mp_guestnames_reserve(&names, CLIENT, NAME+3, KEY("fourth"), NULL) == MP_IPC_LIMIT);
}

int main(void) {
    names_are_not_grants();
    virtual_deadline();
    boundaries();
    puts("PASS: task-local service aliases, no regrant/redirection, idle deadline and unchanged failure output");
    return 0;
}
