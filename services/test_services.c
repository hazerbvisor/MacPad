#include "mp_services.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "services line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)
#define KEY(s) (s), (sizeof(s) - 1)
enum { SERVER = 10, CLIENT = 20, OTHER = 30, PEER = 40 };
typedef struct {
    mp_scheduler sched;
    mp_ipc_t bus;
    mp_services_t dir;
    uint32_t request, reply;
    size_t ticks;
} session;

static void setup(session *s, int extra)
{
    *s = (session){0};
    mp_sched_init(&s->sched);
    mp_ipc_init(&s->bus);
    CHECK(mp_services_init(&s->dir, &s->bus, &s->sched) == MP_IPC_OK);
    CHECK(mp_sched_add(&s->sched, SERVER) == MP_SCHED_OK);
    CHECK(mp_sched_add(&s->sched, CLIENT) == MP_SCHED_OK);
    if (extra) {
        CHECK(mp_sched_add(&s->sched, OTHER) == MP_SCHED_OK);
        CHECK(mp_sched_add(&s->sched, PEER) == MP_SCHED_OK);
    }
}

static void receive(session *s, uint32_t id, uint32_t port, uint32_t sender, const char *expected)
{
    char data[4];
    size_t n;
    uint32_t from;
    CHECK(mp_ipc_receive(&s->bus, id, port, data, sizeof data, &n, &from) == MP_IPC_OK);
    CHECK(n == sizeof data && from == sender && !memcmp(data, expected, n));
}

static mp_task_state step(void *context, uint32_t id)
{
    session *s = context;
    uint32_t destination;
    switch (s->ticks++) {
    case 0:
        CHECK(id == SERVER);
        CHECK(mp_services_register(&s->dir, id, CLIENT, KEY("guest.query"), 1, &s->request) == MP_IPC_OK);
        return MP_TASK_BLOCKED;
    case 1:
        CHECK(id == CLIENT);
        CHECK(mp_services_register(&s->dir, id, SERVER, KEY("guest.reply"), 1, &s->reply) == MP_IPC_OK);
        CHECK(mp_services_lookup(&s->dir, id, KEY("guest.query"), &destination) == MP_IPC_OK);
        CHECK(mp_ipc_send(&s->bus, id, destination, "ping", 4) == MP_IPC_OK);
        CHECK(mp_sched_wake(&s->sched, SERVER) == MP_SCHED_OK);
        return MP_TASK_BLOCKED;
    case 2:
        CHECK(id == SERVER);
        receive(s, id, s->request, CLIENT, "ping");
        CHECK(mp_services_lookup(&s->dir, id, KEY("guest.reply"), &destination) == MP_IPC_OK);
        CHECK(mp_ipc_send(&s->bus, id, destination, "pong", 4) == MP_IPC_OK);
        CHECK(mp_sched_wake(&s->sched, CLIENT) == MP_SCHED_OK);
        return MP_TASK_READY;
    case 3:
        CHECK(id == CLIENT);
        receive(s, id, s->reply, SERVER, "pong");
        CHECK(mp_services_close(&s->dir, id, s->reply) == MP_IPC_OK);
        return MP_TASK_EXITED;
    case 4:
        CHECK(id == SERVER);
        CHECK(mp_services_close(&s->dir, id, s->request) == MP_IPC_OK);
        return MP_TASK_EXITED;
    default:
        return MP_TASK_FAULTED;
    }
}

static void scheduled_exchange(void)
{
    session s;
    setup(&s, 0);
    mp_sched_result r = mp_sched_run(&s.sched, 1, step, &s);
    CHECK(r.status == MP_SCHED_BUDGET && r.ticks == 1 && !r.faults);
    CHECK(mp_sched_state(&s.sched, SERVER) == MP_TASK_BLOCKED);
    CHECK(mp_services_expire(&s.dir) == MP_IPC_OK);
    CHECK(mp_services_close(&s.dir, SERVER, s.request) == MP_IPC_DENIED);
    uint32_t out = 99;
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("extra"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_lookup(&s.dir, SERVER, KEY("guest.query"), &out) == MP_IPC_DENIED);
    CHECK(out == 99);
    r = mp_sched_run(&s.sched, 4, step, &s);
    CHECK(r.status == MP_SCHED_DONE && r.ticks == 4 && !r.faults && s.ticks == 5);
    CHECK(mp_services_expire(&s.dir) == MP_IPC_OK);
    CHECK(mp_ipc_send(&s.bus, CLIENT, s.request, NULL, 0) == MP_IPC_NO_PORT);
    CHECK(mp_ipc_send(&s.bus, SERVER, s.reply, NULL, 0) == MP_IPC_NO_PORT);
}

static void isolation(void)
{
    session s;
    setup(&s, 1);
    uint32_t p = 0, out = 99;
    char key[] = "net.MP-x_1";
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY(key), 1, &p) == MP_IPC_OK);
    key[0] = 'X'; /* The directory owns its copy. */
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY(key), &out) == MP_IPC_NO_PORT);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.MP-x"), &out) == MP_IPC_NO_PORT);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.mp-x_1"), &out) == MP_IPC_NO_PORT);
    CHECK(mp_services_lookup(&s.dir, OTHER, KEY("net.MP-x_1"), &out) == MP_IPC_DENIED);
    CHECK(mp_services_lookup(&s.dir, SERVER, KEY("net.MP-x_1"), &out) == MP_IPC_DENIED);
    CHECK(mp_services_lookup(&s.dir, 999, KEY("net.MP-x_1"), &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, OTHER, CLIENT, KEY("net.MP-x_1"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, SERVER, OTHER, KEY("net.MP-x_1"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, 999, CLIENT, KEY("a"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, SERVER, 999, KEY("a"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, SERVER, SERVER, KEY("a"), 1, &out) == MP_IPC_DENIED);
    CHECK(mp_services_close(&s.dir, OTHER, p) == MP_IPC_DENIED);
    CHECK(mp_ipc_send(&s.bus, OTHER, p, NULL, 0) == MP_IPC_DENIED);
    CHECK(mp_ipc_send(&s.bus, CLIENT, p, NULL, 0) == MP_IPC_DENIED);
    CHECK(out == 99);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.MP-x_1"), &out) == MP_IPC_OK && out == p);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.MP-x_1"), &out) == MP_IPC_OK && out == p);
    CHECK(mp_ipc_send(&s.bus, CLIENT, p, "data", 4) == MP_IPC_OK);
    CHECK(mp_ipc_send(&s.bus, CLIENT, p, NULL, 0) == MP_IPC_FULL);
    size_t n;
    CHECK(mp_ipc_receive(&s.bus, CLIENT, p, NULL, 0, &n, NULL) == MP_IPC_DENIED);
    CHECK(mp_ipc_grant_send(&s.bus, CLIENT, p, OTHER) == MP_IPC_DENIED);
    CHECK(mp_services_close(&s.dir, CLIENT, p) == MP_IPC_DENIED);
    receive(&s, SERVER, p, CLIENT, "data");
    CHECK(mp_services_close(&s.dir, SERVER, p) == MP_IPC_OK);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.MP-x_1"), &out) == MP_IPC_NO_PORT);
    CHECK(mp_services_register(&s.dir, SERVER, OTHER, KEY("net.MP-x_1"), 1, &out) == MP_IPC_OK);
    CHECK(out != p && mp_services_close(&s.dir, SERVER, p) == MP_IPC_NO_PORT);
    CHECK(mp_ipc_send(&s.bus, CLIENT, p, NULL, 0) == MP_IPC_NO_PORT);
    CHECK(mp_ipc_send(&s.bus, CLIENT, out, NULL, 0) == MP_IPC_DENIED);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("net.MP-x_1"), &p) == MP_IPC_DENIED);

    /* Out-of-band close and slot reuse must not redirect a stale lookup. */
    CHECK(mp_ipc_destroy(&s.bus, SERVER, out) == MP_IPC_OK);
    CHECK(mp_ipc_create(&s.bus, SERVER, 1, &p) == MP_IPC_OK && p != out);
    CHECK(mp_services_lookup(&s.dir, OTHER, KEY("net.MP-x_1"), &out) == MP_IPC_NO_PORT);
    CHECK(mp_ipc_send(&s.bus, OTHER, p, NULL, 0) == MP_IPC_DENIED);
    CHECK(mp_services_close(&s.dir, SERVER, p) == MP_IPC_NO_PORT);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("net.MP-x_1"), 1, &out) == MP_IPC_OK);
    CHECK(mp_ipc_destroy(&s.bus, SERVER, p) == MP_IPC_OK);
}

static mp_task_state finish(void *context, uint32_t id)
{
    CHECK(id == SERVER);
    return *(const mp_task_state *)context;
}

static void expiry(mp_task_state terminal, int server_is_owner)
{
    session s;
    setup(&s, 1);
    uint32_t owner = server_is_owner ? SERVER : CLIENT;
    uint32_t client = server_is_owner ? CLIENT : SERVER;
    uint32_t p, other, out;
    CHECK(mp_services_register(&s.dir, owner, client, KEY("one"), 1, &p) == MP_IPC_OK);
    CHECK(mp_services_register(&s.dir, OTHER, PEER, KEY("two"), 1, &other) == MP_IPC_OK);
    CHECK(mp_services_lookup(&s.dir, client, KEY("one"), &out) == MP_IPC_OK && out == p);
    CHECK(mp_ipc_send(&s.bus, client, p, "data", 4) == MP_IPC_OK);
    mp_sched_result r = mp_sched_run(&s.sched, 1, finish, &terminal);
    CHECK(r.ticks == 1 && mp_sched_state(&s.sched, SERVER) == terminal);
    CHECK(mp_services_lookup(&s.dir, SERVER, KEY("one"), &out) == MP_IPC_DENIED);
    CHECK(mp_services_register(&s.dir, CLIENT, SERVER, KEY("other"), 1, &out) == MP_IPC_DENIED);
    if (terminal == MP_TASK_FAULTED) CHECK(mp_ipc_task_exit(&s.bus, SERVER) == MP_IPC_OK);
    if (server_is_owner)
        CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("one"), &out) == MP_IPC_NO_PORT);
    CHECK(mp_services_expire(&s.dir) == MP_IPC_OK);
    CHECK(mp_services_expire(&s.dir) == MP_IPC_OK);
    CHECK(mp_ipc_send(&s.bus, client, p, NULL, 0) == MP_IPC_NO_PORT);
    CHECK(mp_services_register(&s.dir, CLIENT, OTHER, KEY("one"), 1, &out) == MP_IPC_OK && out != p);
    size_t n;
    CHECK(mp_ipc_receive(&s.bus, CLIENT, out, NULL, 0, &n, NULL) == MP_IPC_EMPTY);
    CHECK(mp_services_lookup(&s.dir, PEER, KEY("two"), &out) == MP_IPC_OK && out == other);
}

static void limits(void)
{
    session s;
    setup(&s, 1);
    uint32_t out = 99, p[MP_IPC_MAX_PORTS];
    char buf[MP_SERVICES_NAME_MAX + 1];
    memset(buf, 'x', sizeof buf);
    const char *bad[] = {"", ".x", "x.", "a..b", "a b", "a/b", "\x80", "\n"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        CHECK(mp_services_register(&s.dir, SERVER, CLIENT, bad[i], strlen(bad[i]), 1, &out) == MP_IPC_INVALID);
        CHECK(mp_services_lookup(&s.dir, CLIENT, bad[i], strlen(bad[i]), &out) == MP_IPC_INVALID);
    }
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("a\0b"), 1, &out) == MP_IPC_INVALID);
    CHECK(mp_services_lookup(&s.dir, CLIENT, buf, SIZE_MAX, &out) == MP_IPC_INVALID);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, buf, sizeof buf, 1, &out) == MP_IPC_INVALID);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("x"), 0, &out) == MP_IPC_INVALID);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("x"), MP_IPC_MAX_DEPTH + 1, &out) == MP_IPC_INVALID);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("x"), 1, NULL) == MP_IPC_INVALID);
    CHECK(mp_services_lookup(&s.dir, CLIENT, NULL, 1, &out) == MP_IPC_INVALID);
    CHECK(mp_services_lookup(&s.dir, 0, KEY("x"), &out) == MP_IPC_INVALID);
    CHECK(mp_services_close(NULL, SERVER, 1) == MP_IPC_INVALID);
    CHECK(mp_services_expire(NULL) == MP_IPC_INVALID);
    CHECK(mp_services_init(&s.dir, NULL, &s.sched) == MP_IPC_INVALID);
    CHECK(out == 99);
    for (size_t i = 0; i < MP_SERVICES_CAPACITY; ++i) {
        buf[MP_SERVICES_NAME_MAX - 1] = (char)('a' + i);
        CHECK(mp_services_register(&s.dir, SERVER, CLIENT, buf, MP_SERVICES_NAME_MAX,
                                   MP_IPC_MAX_DEPTH, &p[i]) == MP_IPC_OK);
        CHECK(mp_services_lookup(&s.dir, CLIENT, buf, MP_SERVICES_NAME_MAX, &out) == MP_IPC_OK && out == p[i]);
    }
    out = 99;
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("full"), 1, &out) == MP_IPC_LIMIT && out == 99);
    CHECK(mp_services_close(&s.dir, SERVER, p[0]) == MP_IPC_OK);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("full"), 1, &out) == MP_IPC_OK && out != p[0]);

    setup(&s, 0);
    for (size_t i = 0; i < MP_IPC_MAX_PORTS; ++i)
        CHECK(mp_ipc_create(&s.bus, SERVER, 1, &p[i]) == MP_IPC_OK);
    out = 99;
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("wait"), 1, &out) == MP_IPC_LIMIT && out == 99);
    CHECK(mp_ipc_destroy(&s.bus, SERVER, p[0]) == MP_IPC_OK);
    CHECK(mp_services_register(&s.dir, SERVER, CLIENT, KEY("wait"), 1, &p[0]) == MP_IPC_OK);
    for (uint32_t id = 100; id < 100 + MP_IPC_MAX_SENDERS; ++id) {
        CHECK(mp_sched_add(&s.sched, id) == MP_SCHED_OK);
        CHECK(mp_ipc_grant_send(&s.bus, SERVER, p[0], id) == MP_IPC_OK);
    }
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("wait"), &out) == MP_IPC_LIMIT && out == 99);
    CHECK(mp_ipc_send(&s.bus, CLIENT, p[0], NULL, 0) == MP_IPC_DENIED);
    CHECK(mp_ipc_revoke_send(&s.bus, SERVER, p[0], 100) == MP_IPC_OK);
    CHECK(mp_services_lookup(&s.dir, CLIENT, KEY("wait"), &out) == MP_IPC_OK && out == p[0]);
}

int main(void)
{
    scheduled_exchange();
    isolation();
    expiry(MP_TASK_EXITED, 1);
    expiry(MP_TASK_EXITED, 0);
    expiry(MP_TASK_FAULTED, 1);
    expiry(MP_TASK_FAULTED, 0);
    limits();
    puts("services: scheduled ping/pong, client isolation, stale ports, expiry and limits passed");
    return 0;
}
