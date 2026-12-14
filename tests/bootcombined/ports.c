#include "../../bootroute/mp_bootroute.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum mode {
    SINGLE, SLICED, FULL_BUS, DISABLED, REVOKED_SELF, REVOKED_SEND, RETIRED,
    BAD_OUT, ALIAS, WRONG_RIGHT, WRONG_TASK, WRONG_SOURCE, WRONG_DISPOSITION,
    WRONG_HEADER, NONZERO_TIMEOUT, SHORT_BUFFER,
    SET_SHORT, SET_SEND, EVENT_STEP, EVENT_SLICED, EVENT_DISABLED,
    BAD_RECEIPT, BAD_FILTER, BAD_POLL, BLOCKING_POLL, TIMED_POLL,
    RESET_STEP, RESET_SLICED, MODE_COUNT
};

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "guestports: mode %d line %d services %u, pc %#llx, reason %d\n", \
            (int)m, __LINE__, n, (unsigned long long)r.event.pc, (int)r.event.reason); \
    exit(1); } } while (0)

/* Change one instruction in our private input, never in a live image. */
static int change(uint8_t *bytes, size_t size, enum mode mode) {
    static const uint32_t edits[][2] = {
        [BAD_OUT] = {0x910003e2, 0x911003e2},           /* SP + 1024 */
        [ALIAS] = {0x928001f0, 0x128001f0},             /* W16 instead of X16 */
        [WRONG_RIGHT] = {0xd2800021, 0xd2800041},       /* send once */
        [WRONG_TASK] = {0x2a1403e0, 0x2a1503e0},        /* target is service */
        [WRONG_SOURCE] = {0x2a1503e2, 0x2a1403e2},      /* poly != name */
        [WRONG_DISPOSITION] = {0x52800283, 0x52800263}, /* COPY_SEND */
        [WRONG_HEADER] = {0xf90013e4, 0xf90013ff},      /* different in-memory ID */
        [NONZERO_TIMEOUT] = {0xd2800007, 0xd2800027},
        [SHORT_BUFFER] = {0xd2800506, 0xd2800406},       /* 32 < 28 + 8 */
        [SET_SHORT] = {0x52800506, 0x52800406},          /* short set receive */
        [SET_SEND] = {0x2a0003fa, 0x2a1803fa},           /* use set as port */
        [BAD_RECEIPT] = {0xaa0103e3, 0x913e83e3},        /* off-stack output */
        [BAD_FILTER] = {0x529fff0c, 0x529ffeec},         /* not MACHPORT */
        [BAD_POLL] = {0x910183e3, 0x911003e3},           /* last records off stack */
        [BLOCKING_POLL] = {0x910103e5, 0xaa1f03e5},      /* null timeout */
        [TIMED_POLL] = {0xa9047fff, 0xa9047ff4}          /* nonzero seconds */
    };
    if (mode < BAD_OUT || mode >= RESET_STEP || (mode >= EVENT_STEP && mode <= EVENT_DISABLED)) return 1;
    mp_image image;
    if (!mp_image_open(&image, bytes, size, 0)) return 0;
    size_t start = (size_t)(image.text_addr - image.base);
    size_t end = start + (size_t)image.text_size;
    mp_image_close(&image);
    int hits = 0;
    for (size_t i = start; i+4 <= end; i += 4) {
        uint32_t word = 0;
        for (unsigned j=0; j<4; ++j) word |= (uint32_t)bytes[i+j] << (8*j);
        if (word != edits[mode][0]) continue;
        for (unsigned j=0; j<4; ++j) bytes[i+j] = (uint8_t)(edits[mode][1] >> (8*j));
        ++hits;
    }
    return hits == 1;
}

void mp_test_ports(const uint8_t *app, size_t size, const uint8_t *events, size_t events_size,
                   const uint8_t *reset, size_t reset_size, uint8_t *loader, size_t len, uint64_t slide) {
    for (enum mode m=SINGLE; m<MODE_COUNT; ++m) {
        mp_bootroute r = {0};
        unsigned n = 0, set_calls = 0, event_calls = 0;
        unsigned resets = 0;
        int resetting = m >= RESET_STEP;
        if (resetting) { app = reset; size = reset_size; }
        else if (m >= EVENT_STEP) { app = events; size = events_size; }
        uint8_t *bytes = malloc(size);
        CHECK(bytes);
        memcpy(bytes, app, size);
        CHECK(change(bytes, size, m));
        mp_image a = {0}, l = {0};
        CHECK(mp_image_open(&a, bytes, size, 0) &&
              mp_image_open_bootstrap(&l, loader, len, slide));
        mp_image_seal(&a);
        uint8_t stack[16384];
        mp_startup_t startup;
        const uint64_t base = UINT64_C(0x700000000);
        const char *args[] = {"mp-probe", "7", NULL};
        const char *env[] = {"MACPAD_PROBE=1", NULL};
        const char *apple[] = {"executable_path=/mp-probe", NULL};
        CHECK(mp_startup_build(stack, sizeof stack, base, a.base, args, env, apple, &startup));
        mp_ipc_t bus = {0};
        uint32_t peer, port = 0, replacement = 0;
        unsigned peers = m==FULL_BUS ? MP_IPC_MAX_PORTS-2 : 1;
        for (unsigned i=0; i<peers; ++i) CHECK(mp_ipc_create(&bus, 99, 1, &peer)==MP_IPC_OK);
        CHECK(mp_ipc_grant_send(&bus, 99, peer, 99)==MP_IPC_OK &&
              mp_ipc_send(&bus, 99, peer, "p", 1)==MP_IPC_OK);
        mp_bootroute_config c = {
            .app=&a, .loader=&l, .bus=&bus, .stack=stack,
            .stack_size=sizeof stack, .stack_base=base, .sp=startup.sp,
            .empty_base=UINT64_C(0x180000000), .empty_size=0x4000,
            .absolute=UINT64_C(0x1fffffff0), .sleep=64,
            .pid=1, .kernel=91, .self_name=0x103, .reply_name=0x203
        };
        CHECK(mp_bootroute_open(&r, &c));
        uint32_t first = slide == UINT64_C(0x300000000) ? 0x703u : 0xa0010907u;
        const uint8_t token = (uint8_t)('7' + first);
        CHECK(!mp_guestports_open(&r.endpoints, &r.ports, 0) &&
              !mp_guestports_open(&r.endpoints, &r.ports, 3) &&
              !mp_guestports_open(&r.endpoints, &r.ports, UINT32_MAX-0x700u));
        if (resetting) CHECK(mp_guestports_open_range(&r.endpoints, &r.ports, first, 20));
        else if (m!=DISABLED) CHECK(mp_guestports_open(&r.endpoints, &r.ports, first));
        const uint32_t descriptor = (first & 4) ? 99 : 37;
        if (!resetting && m>=EVENT_STEP && m!=EVENT_DISABLED) {
            CHECK(!mp_guestports_enable_events(&r.endpoints, 2) &&
                  !mp_guestports_enable_events(&r.endpoints, UINT32_MAX) &&
                  mp_guestports_enable_events(&r.endpoints, descriptor) &&
                  !mp_guestports_enable_events(&r.endpoints, descriptor+1));
        }
        const int step = m==SINGLE || m==EVENT_STEP || m==RESET_STEP;
        for (unsigned ticks=0; !r.stopped && ticks<4096; ++ticks) {
            const mp_bootroute_event *e = mp_bootroute_next(&r, step ? 1 : 71, NULL, NULL);
            CHECK(e);
            if (e->reason==MP_ROUTE_LIMIT || !e->app) continue;
            CHECK(e->trap.pc==e->pc && e->trap.resume_pc==e->pc+4 &&
                  e->trap.raw_x16==e->selector && e->trap.resume_pc==r.cpu.pc);
            if (e->reason==MP_ROUTE_UNSUPPORTED_SERVICE) break;
            CHECK(e->reason==MP_ROUTE_RESUME || e->reason==MP_ROUTE_EXITED);
            uint64_t ret = r.cpu.x[0];
            if (e->reason==MP_ROUTE_EXITED) { CHECK(e->selector==1); break; }
            if (n == 17 && e->selector != 4) {
                if (set_calls==20 && resetting) {
                    const mp_guestports *ep = &r.endpoints;
                    CHECK(ep->count == 4 && ep->issued <= 20);
                    if (e->selector == MP_GUESTPORTS_MOD_REFS) {
                        ++resets;
                        CHECK(!ret && ep->closed[3] && !ep->member_of[3] && !ep->names[3].port &&
                              ep->refs[3] == 1 &&
                              mp_ipc_receive_ready(&bus, 1, bus.last_id) == MP_IPC_NO_PORT);
                    }
                    if (e->selector == MP_GUESTPORTS_ALLOCATE && !ret) {
                        CHECK(!ep->closed[3] && !ep->refs[3] && !ep->member_of[3] &&
                              ep->names[3].name == first + 0x100u*(3+resets) &&
                              ep->names[3].port == peers+4+resets &&
                              mp_ipc_receive_ready(&bus, 1, ep->names[3].port) == MP_IPC_EMPTY);
                    }
                    continue;
                }
                if (set_calls==20 && m>=EVENT_STEP) {
                    ++event_calls;
                    const mp_guestports_events *q = &r.endpoints.events;
                    CHECK(event_calls<=20);
                    if (event_calls==1) CHECK(e->selector==MP_GUESTPORTS_KQUEUE &&
                                              ret==descriptor && q->active);
                    if (event_calls==3) CHECK(q->set==r.endpoints.names[1].name &&
                        q->cookie==UINT64_C(0xdead000000000456) && q->armed);
                    if (event_calls==5 || event_calls==6) {
                        CHECK(e->selector==MP_GUESTPORTS_KEVENT &&
                              ret==(uint64_t)(event_calls==5) && !q->armed &&
                              mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port)==MP_IPC_OK);
                    }
                    if (event_calls==11) CHECK(e->selector==MP_GUESTPORTS_KEVENT &&
                                               ret==1 && mp_ipc_receive_ready(&bus, 1, port)==MP_IPC_OK);
                    if (event_calls==14) CHECK(!q->set && !q->cookie && !q->armed);
                    continue;
                }
                ++set_calls;
                CHECK(set_calls <= 20);
                if (set_calls == 3) {
                    CHECK(r.endpoints.count==4 && !r.endpoints.names[1].port &&
                          !r.endpoints.names[2].port && r.endpoints.names[3].port &&
                          bus.last_id==peers+4);
                }
                if (set_calls == 11) {
                    CHECK(mp_ipc_receive_ready(&bus, 1, port)==MP_IPC_OK &&
                          mp_ipc_receive_ready(&bus, 99, port)==MP_IPC_DENIED &&
                          mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port)==MP_IPC_EMPTY);
                }
                if (set_calls == 14) {
                    CHECK(e->selector==MP_GUESTPORTS_MOVE && ret==17 &&
                          r.endpoints.member_of[0]==r.endpoints.names[2].name &&
                          mp_ipc_receive_ready(&bus, 1, port)==MP_IPC_OK);
                }
                continue;
            }
            switch (n++) {
            case 0: CHECK(e->selector==20 && ret==1); break;
            case 1:
                CHECK(e->selector==MP_GUESTINIT_TASK_SELF && ret==c.self_name &&
                      bus.last_id==peers+2);
                if (m==REVOKED_SELF)
                    CHECK(mp_ipc_revoke_send(&bus, c.kernel, r.ports.self.port, 1)==MP_IPC_OK);
                break;
            case 2:
                CHECK(e->selector==MP_GUESTPORTS_ALLOCATE);
                if (m==FULL_BUS) { CHECK(ret==6 && !r.endpoints.count); break; }
                port = r.endpoints.names[0].port;
                CHECK(!ret && port && r.endpoints.count==1 && port!=first &&
                      r.endpoints.names[0].name==first &&
                      mp_ipc_check_send(&bus, 1, port, 1)==MP_IPC_DENIED);
                break;
            case 3: CHECK(e->selector==MP_GUESTPORTS_MSG2 && ret==0x10000003); break;
            case 4:
                CHECK(e->selector==MP_GUESTPORTS_INSERT && !ret &&
                      mp_ipc_check_send(&bus, 1, port, 1)==MP_IPC_OK &&
                      mp_ipc_check_send(&bus, 99, port, 1)==MP_IPC_DENIED &&
                      mp_ipc_send(&bus, 99, port, NULL, 0)==MP_IPC_DENIED);
                if (m==REVOKED_SEND) CHECK(mp_ipc_revoke_send(&bus, 1, port, 1)==MP_IPC_OK);
                if (m==RETIRED) {
                    CHECK(mp_ipc_destroy(&bus, 1, port)==MP_IPC_OK &&
                          mp_ipc_create(&bus, 1, 1, &replacement)==MP_IPC_OK &&
                          replacement!=port && mp_ipc_grant_send(&bus, 1, replacement, 1)==MP_IPC_OK);
                }
                break;
            case 17: CHECK(e->selector==4 && ret==1); break;
            default:
                CHECK(e->selector==MP_GUESTPORTS_MSG2 && n<=17);
                if (m==REVOKED_SEND || m==RETIRED) CHECK(n==6 && ret==0x10000003);
                else CHECK(ret==(n==11 ? 0x10000004u : n==17 ? 0x10004003u : 0u));
            }
        }
        CHECK(r.stopped && r.entered && l.sealed);
        uint8_t out[8];
        size_t used;
        if (m==SINGLE || m==SLICED || m==EVENT_STEP || m==EVENT_SLICED || resetting) {
            CHECK(event_calls==(!resetting && m>=EVENT_STEP ? 20u : 0u) && !r.endpoints.events.active);
            if (resetting) CHECK(resets==16 && r.endpoints.issued==20 && r.endpoints.refs[3]==1);
            CHECK(set_calls==20 && !r.endpoints.member_of[0] &&
                  r.endpoints.member_of[3]==r.endpoints.names[1].name &&
                  mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port)==MP_IPC_EMPTY);
            CHECK(n==18 && r.process.exited && r.process.status==42 && r.cpu.sp==c.sp &&
                  r.process.out.size==1 && r.process.out.bytes[0]==token+4 &&
                  mp_ipc_receive(&bus, 1, port, out, sizeof out, &used, NULL)==MP_IPC_EMPTY);
        } else if (m>=EVENT_DISABLED) {
            const mp_guestports_events *q = &r.endpoints.events;
            CHECK(n==17 && set_calls==20 && !r.process.exited && !r.process.out.size &&
                  r.event.reason==MP_ROUTE_UNSUPPORTED_SERVICE);
            if (m==EVENT_DISABLED) {
                CHECK(!event_calls && r.event.selector==MP_GUESTPORTS_KQUEUE && !q->active);
            } else if (m==BAD_RECEIPT || m==BAD_FILTER) {
                CHECK(event_calls==2 && r.event.selector==MP_GUESTPORTS_KEVENT &&
                      q->active && !q->set && !q->cookie && !q->armed);
                if (m==BAD_RECEIPT)
                    CHECK(r.event.denied==MP_ROUTE_COPYOUT && r.event.size==32);
            } else {
                CHECK(event_calls==4 && r.event.selector==MP_GUESTPORTS_KEVENT &&
                      q->active && q->armed && q->set==r.endpoints.names[1].name &&
                      mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port)==MP_IPC_OK);
                if (m==BAD_POLL)
                    CHECK(r.event.denied==MP_ROUTE_COPYOUT && r.event.size==3200);
            }
        } else if (m==SET_SHORT || m==SET_SEND) {
            CHECK(n==17 && !r.process.exited && !r.process.out.size &&
                  r.event.reason==MP_ROUTE_UNSUPPORTED_SERVICE);
            if (m==SET_SEND) {
                CHECK(set_calls==3 && r.event.selector==MP_GUESTPORTS_INSERT &&
                      !r.endpoints.refs[1]);
            } else {
                CHECK(set_calls==9 && r.event.selector==MP_GUESTPORTS_MSG2 &&
                      !r.endpoints.next_member[1] &&
                      mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port)==MP_IPC_OK);
                for (int j=0; j<2; ++j)
                    CHECK(mp_ipc_receive(&bus, 1, port, out, sizeof out, &used, NULL)==MP_IPC_OK &&
                          used==8 && out[4]==(uint8_t)first);
            }
        } else if (m==FULL_BUS || m==REVOKED_SEND || m==RETIRED) {
            CHECK(r.process.exited && !r.process.out.size && r.process.status==(m==FULL_BUS?6:65) &&
                  n==(m==FULL_BUS?3u:6u));
        } else {
            CHECK(r.event.reason==MP_ROUTE_UNSUPPORTED_SERVICE && !r.process.out.size &&
                  !r.process.exited && mp_bootroute_next(&r, 1, NULL, NULL)==&r.event &&
                  n==(m==DISABLED ? 1u : m==SHORT_BUFFER ? 11u :
                      m==WRONG_HEADER || m==NONZERO_TIMEOUT ? 3u :
                      m==WRONG_TASK || m==WRONG_SOURCE || m==WRONG_DISPOSITION ? 4u : 2u));
            if (n<=2) CHECK(!r.endpoints.count && bus.last_id==peers+2);
            if (m==BAD_OUT) CHECK(r.event.denied==MP_ROUTE_COPYOUT && r.event.size==4);
            if (n==3 || n==4) CHECK(mp_ipc_check_send(&bus, 1, port, 1)==MP_IPC_DENIED);
            if (m==SHORT_BUFFER) {
                CHECK(mp_ipc_receive(&bus, 1, port, out, sizeof out, &used, NULL)==MP_IPC_OK &&
                      used==8 && out[4]==token);
            }
        }
        uint32_t other = r.endpoints.count==4 ? r.endpoints.names[3].port : 0;
        mp_bootroute_close(&r);
        if (other) CHECK(mp_ipc_receive_ready(&bus, 1, other)==MP_IPC_NO_PORT);
        if (port) CHECK(mp_ipc_send(&bus, 1, port, NULL, 0)==MP_IPC_NO_PORT);
        if (replacement)
            CHECK(mp_ipc_receive(&bus, 1, replacement, out, sizeof out, &used, NULL)==MP_IPC_EMPTY);
        CHECK(mp_ipc_receive(&bus, 99, peer, out, sizeof out, &used, NULL)==MP_IPC_OK &&
              used==1 && out[0]=='p');
        mp_image_close(&l);
        mp_image_close(&a);
        free(bytes);
    }
}
