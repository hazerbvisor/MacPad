/* Bounded task bootstrap over two guest-only inline-message queues. No Mach
 * traps or host process services. The scheduler supplies both identities. */
#include "mp_darwinmsg.h"
#include "mp_services.h"

#include <stdio.h>
#include <string.h>

enum { PROVIDER = 1, CLIENT, REQUEST = 0x4d01, ACK = 0x4d02 };
enum { TX = 0x1000, RX = 0x2000, MSG = 28, FRAME = 36 };
static const char required[] = "org.macpad.probe";
static const char response[] = "org.macpad.reply";

typedef struct {
    mp_guestdata_t memory;
    mp_darwinmsg_name_t inbox, peer;
} task;

typedef struct {
    mp_ipc_t bus;
    mp_scheduler scheduler;
    mp_services_t directory;
    task provider, client;
    mp_ipc_status_t lookup;
    uint32_t challenge, previous_ack, observed_ack;
    unsigned waits, sends, receives, started;
} session;

static void put32(uint8_t *p, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(n >> (8 * i));
}

static uint32_t get32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int setup(session *s, task *t, uint32_t id, uint32_t other, const char *name) {
    mp_guestdata_init(&t->memory);
    t->inbox = (mp_darwinmsg_name_t){id, 0x100u + id, 0};
    t->peer = (mp_darwinmsg_name_t){id, 0x200u + id, 0};
    return mp_guestdata_add(&t->memory, TX, MSG, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK &&
           mp_guestdata_add(&t->memory, RX, FRAME, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK &&
           mp_services_register(&s->directory, id, other, name, strlen(name), 1,
                                &t->inbox.port) == MP_IPC_OK;
}

static int send_packet(session *s, task *t, uint32_t id, uint32_t value) {
    uint8_t bytes[MSG] = {0};
    put32(bytes, 19); /* Remote COPY_SEND, no reply right or voucher. */
    put32(bytes + 4, MSG);
    put32(bytes + 8, t->peer.name);
    put32(bytes + 20, id);
    put32(bytes + 24, value);
    if (mp_guestdata_write(&t->memory, TX, bytes, MSG) != MP_GUESTDATA_OK ||
        mp_darwinmsg_send(&s->bus, &t->memory, t->peer.task, &t->peer,
                          TX, MSG, MP_DARWINMSG_SEND) != MP_IPC_OK) return 0;
    ++s->sends;
    return 1;
}

static mp_ipc_status_t take(session *s, task *t) {
    return mp_darwinmsg_receive(&s->bus, &t->memory, t->inbox.task, &t->inbox,
                                RX, FRAME, t->inbox.name, MP_DARWINMSG_RECEIVE);
}

/* Validate the full received header and minimal trailer, not just the nonce. */
static int unpack(session *s, task *t, uint32_t id, uint32_t *value) {
    uint8_t bytes[FRAME];
    if (mp_guestdata_read(&t->memory, RX, bytes, FRAME) != MP_GUESTDATA_OK ||
        get32(bytes) != (17u << 8) || get32(bytes + 4) != MSG ||
        get32(bytes + 8) || get32(bytes + 12) != t->inbox.name ||
        get32(bytes + 16) || get32(bytes + 20) != id ||
        get32(bytes + MSG) || get32(bytes + MSG + 4) != 8) return 0;
    *value = get32(bytes + 24);
    ++s->receives;
    return 1;
}

static mp_task_state step(void *context, uint32_t id) {
    session *s = context;
    uint32_t token;
    if (id == PROVIDER) {
        task *p = &s->provider;
        if (p->peer.port) return MP_TASK_EXITED; /* The client has consumed the ACK. */
        const mp_ipc_status_t status = take(s, p);
        if (status == MP_IPC_EMPTY) {
            ++s->waits;
            return MP_TASK_BLOCKED;
        }
        if (status != MP_IPC_OK || !unpack(s, p, REQUEST, &token) ||
            mp_services_lookup(&s->directory, id, response, sizeof response-1,
                               &p->peer.port) != MP_IPC_OK ||
            !send_packet(s, p, ACK, s->previous_ack ? s->previous_ack : token) ||
            mp_sched_wake(&s->scheduler, CLIENT) != MP_SCHED_OK) return MP_TASK_FAULTED;
        /* Keep this endpoint alive for one more round-robin turn. */
        return MP_TASK_READY;
    }
    if (id != CLIENT) return MP_TASK_FAULTED;
    task *c = &s->client;
    if (!c->peer.port) {
        s->lookup = mp_services_lookup(&s->directory, id, required, sizeof required-1,
                                       &c->peer.port);
        if (s->lookup != MP_IPC_OK || !send_packet(s, c, REQUEST, s->challenge) ||
            mp_sched_wake(&s->scheduler, PROVIDER) != MP_SCHED_OK) return MP_TASK_FAULTED;
        return MP_TASK_BLOCKED;
    }
    if (take(s, c) != MP_IPC_OK || !unpack(s, c, ACK, &s->observed_ack) ||
        s->observed_ack != s->challenge) return MP_TASK_FAULTED;
    ++s->started; /* Only reachable after validating the ACK in the client's memory. */
    return MP_TASK_EXITED;
}

static int untouched(const task *t) {
    uint8_t bytes[FRAME], zero[FRAME] = {0};
    return mp_guestdata_read(&t->memory, RX, bytes, FRAME) == MP_GUESTDATA_OK &&
           memcmp(bytes, zero, FRAME) == 0;
}

/* A nonzero previous_ack injects an old, well-formed provider reply. */
static int run(const char *registration, uint32_t token, uint32_t previous_ack) {
    if (!token || token == previous_ack) return 0;
    session s = {.challenge = token, .previous_ack = previous_ack, .lookup = MP_IPC_INVALID};
    mp_ipc_init(&s.bus);
    mp_sched_init(&s.scheduler);
    if (mp_sched_add(&s.scheduler, PROVIDER) != MP_SCHED_OK ||
        mp_sched_add(&s.scheduler, CLIENT) != MP_SCHED_OK ||
        mp_services_init(&s.directory, &s.bus, &s.scheduler) != MP_IPC_OK ||
        !setup(&s, &s.provider, PROVIDER, CLIENT, registration) ||
        !setup(&s, &s.client, CLIENT, PROVIDER, response)) return 0;

    mp_sched_result result = {0};
    for (unsigned i = 0; i < 8; ++i) {
        result = mp_sched_run(&s.scheduler, 1, step, &s);
        if (mp_services_expire(&s.directory) != MP_IPC_OK) return 0;
        if (result.status != MP_SCHED_BUDGET) break;
    }
    if (s.waits != 1 || take(&s, &s.provider) != MP_IPC_NO_PORT ||
        take(&s, &s.client) != MP_IPC_NO_PORT) return 0;
    if (strcmp(registration, required))
        return result.status == MP_SCHED_WAITING && result.faults == 1 &&
               mp_sched_state(&s.scheduler, CLIENT) == MP_TASK_FAULTED &&
               mp_sched_state(&s.scheduler, PROVIDER) == MP_TASK_BLOCKED &&
               s.lookup == MP_IPC_NO_PORT && !s.client.peer.port && !s.provider.peer.port &&
               !s.started && !s.sends && !s.receives &&
               untouched(&s.client) && untouched(&s.provider);
    if (result.status != MP_SCHED_DONE || s.lookup != MP_IPC_OK ||
        s.client.peer.port != s.provider.inbox.port || s.provider.peer.port != s.client.inbox.port ||
        s.sends != 2 || s.receives != 2 ||
        mp_sched_state(&s.scheduler, PROVIDER) != MP_TASK_EXITED) return 0;
    if (previous_ack)
        return result.faults == 1 && s.observed_ack == previous_ack && !s.started &&
               mp_sched_state(&s.scheduler, CLIENT) == MP_TASK_FAULTED;
    return !result.faults && s.observed_ack == token && s.started == 1 &&
           mp_sched_state(&s.scheduler, CLIENT) == MP_TASK_EXITED;
}

int main(void) {
    const uint32_t first = UINT32_C(0x41007fbe), second = UINT32_C(0xfecad142);
    if (!run(required, first, 0) || !run(required, second, 0)) {
        fputs("FAIL: service bootstrap required an exact guest acknowledgement\n", stderr);
        return 1;
    }
    puts("PASS: two task-local queues exchanged a startup token; stale ports expired");
    /* Only change the registered name. A real, live, unrelated endpoint exists. */
    if (!run("org.macpad.probE", first, 0)) {
        fputs("FAIL: missing prerequisite was not isolated\n", stderr);
        return 1;
    }
    puts("PASS: missing prerequisite faulted only the client; no messages or startup");
    if (!run(required, second, first)) {
        fputs("FAIL: stale acknowledgement was not isolated\n", stderr);
        return 1;
    }
    puts("PASS: stale acknowledgement reached the client but did not start it");
    return 0;
}
