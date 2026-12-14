#include "../../bootroute/mp_bootroute.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ALIAS = 0x6303, KERNEL = 91, SERVER = 1, CLIENT = 73 };
enum control { ROUNDTRIP, REVOKE, SERVER_GONE, CLIENT_GONE, WRONG_ALIAS, REVOKE_COPY, END_CONTROL };
#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guest peers line %d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

#ifdef MP_PEERS_REPLAY
#include "../../jitreplay/mp_replay.h"
static mp_replay_stats stats;
/* Differential check at every arithmetic boundary, not just process exit.
 * The caller retains ownership of the PC; leaves can change only X and SP. */
static int block(void *ctx, mp_cpu *state, const uint8_t *text, size_t n) {
    (void)ctx;
    mp_cpu ref = *state;
    uint64_t pc = ref.pc;
    CHECK(mp_cpu_run(&ref, text, n, pc, n/4)==MP_CPU_LIMIT && ref.pc==pc+n);
    CHECK(mp_replay_backend(&stats, state, text, n)==1);
    CHECK(!memcmp(state->x, ref.x, sizeof ref.x) && state->sp==ref.sp && state->pc==pc &&
          state->nzcv==ref.nzcv && state->tpidr_el0==ref.tpidr_el0 &&
          state->tpidrro_el0==ref.tpidrro_el0);
    return 1;
}
#elif defined(MP_PEERS_CAPTURE)
static int block(void *ctx, mp_cpu *state, const uint8_t *text, size_t n) {
    (void)ctx; (void)state;
    fputs("peer: ", stdout);
    for (size_t i=0; i<n; ++i) printf("%02x", (unsigned)text[i]);
    putchar('\n');
    return 0;
}
#else
static const mp_cpu_backend block = NULL;
#endif

typedef struct {
    mp_bootroute r;
    mp_image app, loader;
    uint8_t *a, *l, stack[16384];
    unsigned step;
} node;

static node *start(mp_ipc_t *bus, uint32_t pid, uint32_t first, unsigned step,
                   const uint8_t *app, size_t size, const uint8_t *loader, size_t len, uint64_t slide) {
    node *n = calloc(1, sizeof *n);
    CHECK(n);
    n->a = malloc(size);
    n->l = malloc(len);
    CHECK(n->a && n->l);
    n->step = step;
    memcpy(n->a, app, size);
    memcpy(n->l, loader, len);
    CHECK(mp_image_open(&n->app, n->a, size, 0) &&
          mp_image_open_bootstrap(&n->loader, n->l, len, slide));
    mp_image_seal(&n->app);
    const char *args[] = {"mp-probe", "7", NULL};
    const char *env[] = {"MACPAD_PROBE=1", NULL};
    const char *apple[] = {"executable_path=/mp-probe", NULL};
    const uint64_t base = UINT64_C(0x700000000);
    mp_startup_t startup;
    CHECK(mp_startup_build(n->stack, sizeof n->stack, base, n->app.base, args, env, apple, &startup));
    mp_bootroute_config c = {
        .app=&n->app, .loader=&n->loader, .bus=bus, .stack=n->stack,
        .stack_size=sizeof n->stack, .stack_base=base, .sp=startup.sp,
        .empty_base=UINT64_C(0x180000000), .empty_size=0x4000,
        .absolute=UINT64_C(0x1fffffff0), .sleep=64,
        .pid=pid, .kernel=KERNEL, .self_name=0x103, .reply_name=0x203
    };
    CHECK(mp_bootroute_open(&n->r, &c) && mp_guestports_open(&n->r.endpoints, &n->r.ports, first));
    if (pid==SERVER) CHECK(mp_guestports_enable_events(&n->r.endpoints, 37));
    return n;
}

static void finish(node *n) {
    if (!n) return;
    mp_bootroute_close(&n->r);
    mp_image_close(&n->loader);
    mp_image_close(&n->app);
    free(n->a);
    free(n->l);
    free(n);
}

/* Switch only at guest traps. No injected CPU results, packets or wakeups. */
static uint64_t until(node *n, uint64_t selector) {
    mp_bootroute *r = &n->r;
    for (unsigned i=0; i<4096 && !r->stopped; ++i) {
        const mp_bootroute_event *e = mp_bootroute_next(r, n->step, n->step > 1 ? block : NULL, NULL);
        CHECK(e);
        if (e->reason==MP_ROUTE_LIMIT || !e->app) continue;
        if (!selector && r->stopped) return e->reason;
        if (e->reason!=MP_ROUTE_RESUME) {
            fprintf(stderr, "pid %u reason %d selector %#llx pc %#llx return %#llx\n",
                    r->process.pid, e->reason, (unsigned long long)e->selector,
                    (unsigned long long)e->pc, (unsigned long long)r->cpu.x[0]);
            exit(1);
        }
        if (e->selector==selector) return r->cpu.x[0];
    }
    CHECK(0);
    return 0;
}

/* Inspect a private bus copy. The receiving guest still has to do the work. */
static void packet(const mp_ipc_t *bus, const node *receiver, uint32_t sender, uint32_t value) {
    mp_ipc_t copy = *bus;
    uint8_t b[8];
    size_t used;
    uint32_t from;
    uint32_t port = receiver->r.endpoints.names[0].port;
    CHECK(mp_ipc_receive(&copy, receiver->r.process.pid, port, b, sizeof b, &used, &from)==MP_IPC_OK &&
          from==sender && used==sizeof b && b[0]==0x53 && b[1]==2 && !b[2] && !b[3]);
    for (unsigned i=0; i<4; ++i) CHECK(b[4+i]==(uint8_t)(value>>(8*i)));
    CHECK(mp_ipc_receive_ready(&copy, receiver->r.process.pid, port)==MP_IPC_EMPTY);
}

void mp_test_peers(const uint8_t *app, size_t size, const uint8_t *loader, size_t len, uint64_t slide) {
#ifdef MP_PEERS_REPLAY
    stats = (mp_replay_stats){0};
#endif
    for (enum control m=ROUNDTRIP; m<END_CONTROL; ++m) for (int sliced=0; sliced<2; ++sliced) {
        mp_ipc_t bus = {0};
        node *s = start(&bus, SERVER, 0x7103, sliced ? 71 : 1, app, size, loader, len, slide);
        node *c = start(&bus, CLIENT, sliced ? 0xa0068007 : 0x4103, sliced ? 17 : 1,
                        app, size, loader, len, slide);
        mp_guestports *service = &s->r.endpoints, *client = &c->r.endpoints;
        CHECK(!mp_guestports_bind_send(client, ALIAS, service, service->first));
        CHECK(!until(s, MP_GUESTPORTS_ALLOCATE) && !until(c, MP_GUESTPORTS_INSERT));
        const uint32_t name = service->names[0].name, local = client->names[0].name;
        const uint32_t old = service->names[0].port;
        CHECK(!mp_guestports_bind_send(client, ALIAS, service, name)); /* no MAKE_SEND yet */
        CHECK(!until(s, MP_GUESTPORTS_INSERT));
        CHECK(!mp_guestports_bind_send(client, ALIAS, client, local));
        if (m==ROUNDTRIP) {
            /* A fully started peer on another private bus has matching
             * numeric names/IDs but cannot be joined to this session. */
            mp_ipc_t other = {0};
            node *foreign = start(&other, SERVER, name, 31, app, size, loader, len, slide);
            CHECK(!until(foreign, MP_GUESTPORTS_INSERT));
            CHECK(!mp_guestports_bind_send(client, ALIAS, &foreign->r.endpoints, name));
            CHECK(mp_ipc_check_send(&other, SERVER, foreign->r.endpoints.names[0].port,
                                    CLIENT)==MP_IPC_DENIED);
            finish(foreign);
        }
        CHECK(!mp_guestports_bind_send(client, ALIAS, service, name+0x100));
        const uint32_t reserved[] = {0, UINT32_MAX, 0x103, 0x203, local, local+0x700};
        for (size_t i=0; i<sizeof reserved/sizeof *reserved; ++i)
            CHECK(!mp_guestports_bind_send(client, reserved[i], service, name));
        CHECK(mp_ipc_grant_send(&bus, SERVER, old, CLIENT)==MP_IPC_OK);
        CHECK(!mp_guestports_bind_send(client, ALIAS, service, name)); /* don't adopt */
        CHECK(mp_ipc_revoke_send(&bus, SERVER, old, CLIENT)==MP_IPC_OK);
        CHECK(mp_ipc_revoke_send(&bus, KERNEL, c->r.ports.self.port, CLIENT)==MP_IPC_OK);
        CHECK(!mp_guestports_bind_send(client, ALIAS, service, name));
        CHECK(mp_ipc_grant_send(&bus, KERNEL, c->r.ports.self.port, CLIENT)==MP_IPC_OK);
        CHECK(mp_ipc_check_send(&bus, SERVER, old, CLIENT)==MP_IPC_DENIED);
        CHECK(mp_guestports_bind_send(client, ALIAS+(m==WRONG_ALIAS), service, name));
        CHECK(mp_guestports_bind_send(service, ALIAS, client, local));
        CHECK(!mp_guestports_bind_send(client, ALIAS+2, service, name));
        CHECK(until(s, MP_GUESTPORTS_KEVENT)==1);
        if (m==REVOKE_COPY) CHECK(mp_ipc_revoke_send(&bus, SERVER, old, CLIENT)==MP_IPC_OK);
        if (m==WRONG_ALIAS || m==REVOKE_COPY) {
            CHECK(until(c, 0)==MP_ROUTE_UNSUPPORTED_SERVICE &&
                  c->r.event.selector==MP_GUESTPORTS_INSERT && client->remote_refs==1 &&
                  mp_ipc_receive_ready(&bus, SERVER, old)==MP_IPC_EMPTY);
            if (m==REVOKE_COPY) CHECK(mp_ipc_check_send(&bus, SERVER, old, CLIENT)==MP_IPC_DENIED);
        } else {
            CHECK(!until(c, MP_GUESTPORTS_DEALLOC) && client->remote_refs==1);
            CHECK(until(c, MP_GUESTPORTS_MOD_REFS)==17 &&
                  until(c, MP_GUESTPORTS_MSG2)==0x10004002);
            if (m==REVOKE) {
                CHECK(mp_ipc_revoke_send(&bus, SERVER, old, CLIENT)==MP_IPC_OK &&
                      !mp_guestports_bind_send(client, ALIAS, service, name));
            }
            if (m==SERVER_GONE) {
                finish(s);
                s = NULL;
                CHECK(!client->receiver && !client->sender);
            }
            if (m==REVOKE || m==SERVER_GONE) {
                CHECK(until(c, MP_GUESTPORTS_MSG2)==0x10000003 &&
                      mp_ipc_receive_ready(&bus, SERVER, old)==
                          (s ? MP_IPC_EMPTY : MP_IPC_NO_PORT));
            } else {
                for (unsigned i=2; i; --i) {
                    CHECK(!until(c, MP_GUESTPORTS_MSG2) && service->events.armed);
                    packet(&bus, s, CLIENT, local+i);
                    if (m==CLIENT_GONE) {
                        finish(c);
                        c = NULL;
                        CHECK(!service->receiver && !service->sender &&
                              mp_ipc_check_send(&bus, SERVER, old, CLIENT)==MP_IPC_DENIED);
                    }
                    CHECK(until(s, MP_GUESTPORTS_KEVENT)==1 && !service->events.armed);
                    CHECK(!until(s, MP_GUESTPORTS_KEVENT) && !until(s, MP_GUESTPORTS_MSG2));
                    if (!c) { CHECK(until(s, MP_GUESTPORTS_MSG2)==0x10000003); break; }
                    CHECK(!until(s, MP_GUESTPORTS_MSG2));
                    packet(&bus, c, SERVER, local+i+7);
                    CHECK(!until(c, MP_GUESTPORTS_MSG2));
                }
                if (c) {
                    CHECK(!until(s, MP_GUESTPORTS_CLOSE) && !s->r.stopped);
                    CHECK(!service->receiver && !service->sender && !service->remote_refs &&
                          !client->receiver && !client->sender && client->remote_refs==1);
                    const uint32_t fresh = service->names[0].port;
                    CHECK(fresh!=old && service->names[0].name!=name &&
                          !mp_guestports_bind_send(client, ALIAS, service, service->names[0].name) &&
                          mp_ipc_check_send(&bus, SERVER, fresh, CLIENT)==MP_IPC_DENIED &&
                          mp_ipc_check_send(&bus, CLIENT, client->names[0].port, SERVER)==MP_IPC_DENIED);
                    CHECK(until(c, 0)==MP_ROUTE_EXITED && c->r.process.status==42 && !client->remote_refs);
                    CHECK(mp_ipc_receive_ready(&bus, SERVER, fresh)==MP_IPC_EMPTY);
                    CHECK(until(s, 0)==MP_ROUTE_EXITED && s->r.process.status==42);
                }
            }
        }
        finish(s);
        finish(c);
        for (int i=0; i<MP_IPC_MAX_PORTS; ++i) CHECK(!bus.ports[i].id);
    }
#ifdef MP_PEERS_REPLAY
    CHECK(stats.accepted && !stats.declined);
    printf("guest peers: %zu arithmetic leaves matched interpreter, no misses\n", stats.accepted);
#endif
}

void mp_test_bootstrap_route(const uint8_t *app, size_t size, const uint8_t *loader,
                              size_t len, uint64_t slide) {
#ifdef MP_PEERS_REPLAY
    stats = (mp_replay_stats){0};
#endif
    mp_ipc_t bus = {0};
    node *s = start(&bus, SERVER, 0x7113, 71, app, size, loader, len, slide);
    node *c = start(&bus, CLIENT, 0x5203, 17, app, size, loader, len, slide);
    mp_guestports *service = &s->r.endpoints, *client = &c->r.endpoints;
    CHECK(!until(s, MP_GUESTPORTS_INSERT) && !until(c, MP_GUESTPORTS_INSERT));
    const uint32_t name = service->names[0].name, port = service->names[0].port;
    const uint32_t local = client->names[0].name;
    const uint32_t alias = slide == UINT64_C(0x300000000) ? 0x864103 : 0xf8108403;
    CHECK(mp_guestports_inherit_bootstrap(client, alias, service, name));
    CHECK(!client->remote_refs && mp_ipc_check_send(&bus, SERVER, port, CLIENT)==MP_IPC_DENIED);
    CHECK(mp_guestports_bind_send(service, ALIAS, client, local));
    CHECK(until(s, MP_GUESTPORTS_KEVENT)==1);
    for (unsigned i=1; i<=2; ++i) {
        CHECK(!until(c, MP_GUESTPORTS_MSG2) && c->r.event.trap.raw_x16==MP_GUESTPORTS_MSG2 &&
              c->r.cpu.x[1]==UINT64_C(0x200000003) && client->remote_refs==i);
        CHECK(mp_ipc_check_send(&bus, SERVER, port, CLIENT)==MP_IPC_OK &&
              mp_ipc_receive_ready(&bus, CLIENT, c->r.ports.reply.port)==MP_IPC_EMPTY &&
              mp_ipc_receive_ready(&bus, SERVER, port)==MP_IPC_EMPTY);
    }
    CHECK(!until(c, MP_GUESTPORTS_DEALLOC) && client->remote_refs==1);
    CHECK(!until(c, MP_GUESTPORTS_INSERT) && client->remote_refs==2);
    CHECK(!until(c, MP_GUESTPORTS_DEALLOC) && client->remote_refs==1);
    CHECK(until(c, MP_GUESTPORTS_MOD_REFS)==17 &&
          until(c, MP_GUESTPORTS_MSG2)==0x10004002);
    for (unsigned i=2; i; --i) {
        CHECK(!until(c, MP_GUESTPORTS_MSG2) && service->events.armed);
        packet(&bus, s, CLIENT, local+i);
        CHECK(until(s, MP_GUESTPORTS_KEVENT)==1 && !service->events.armed);
        CHECK(!until(s, MP_GUESTPORTS_KEVENT) && !until(s, MP_GUESTPORTS_MSG2));
        CHECK(!until(s, MP_GUESTPORTS_MSG2));
        packet(&bus, c, SERVER, local+i+7);
        CHECK(!until(c, MP_GUESTPORTS_MSG2));
    }
    CHECK(!until(s, MP_GUESTPORTS_CLOSE) && !client->receiver && client->remote_refs==1);
    CHECK(until(c, 0)==MP_ROUTE_EXITED && c->r.process.status==42 && !client->remote_refs);
    CHECK(until(s, 0)==MP_ROUTE_EXITED && s->r.process.status==42);
    finish(s);
    finish(c);
    for (int i=0; i<MP_IPC_MAX_PORTS; ++i) CHECK(!bus.ports[i].id);
#ifdef MP_PEERS_REPLAY
    CHECK(stats.accepted && !stats.declined);
    printf("guest bootstrap: %zu arithmetic leaves matched interpreter, no misses\n", stats.accepted);
#endif
}
