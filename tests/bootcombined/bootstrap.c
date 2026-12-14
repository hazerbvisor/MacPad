#include "../../guestports/mp_guestports.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(t) do { if (!(t)) { \
    fprintf(stderr, "bootstrap profile line %d: %s\n", __LINE__, #t); exit(1); \
} } while (0)

enum { CLIENT=91, SERVER=73, KERNEL=101, BUFFER=0x4000 };
enum { REQ=36, REPLY=40, TRAILER=8 };
#define ALIAS UINT32_C(0xf8108403)
typedef struct {
    mp_ipc_t bus;
    mp_guestinit c, s;
    mp_guestports client, server;
    uint8_t bytes[96];
    uint64_t base;
    int ro;
} fixture;

static void le(uint8_t *b, uint64_t x, size_t count) {
    for (size_t i=0; i<count; ++i) b[i]=(uint8_t)(x>>(8*i));
}

static int code(void *unused, uint64_t addr, uint8_t *data, size_t n) {
    static const uint8_t svc[] = {1,16,0,212};
    (void)unused;
    if (addr!=0x1000 || n!=sizeof svc) return 0;
    memcpy(data, svc, n);
    return 1;
}

static uint8_t *window(void *ctx, uint64_t addr, size_t n, int writable) {
    fixture *f = ctx;
    return addr==f->base && n<=sizeof f->bytes && !(writable && f->ro) ? f->bytes : NULL;
}

static mp_cpu regs(uint64_t sel) {
    return (mp_cpu){.pc=0x1000, .nzcv=0x60000000, .x={[16]=sel}};
}

static mp_darwin_result trap(fixture *f, mp_guestports *p, uint32_t pid, mp_cpu *c) {
    mp_darwin_trap t;
    mp_cpu_stop stop=mp_cpu_run_mapped(c,1,code,NULL,NULL,NULL);
    CHECK(stop==MP_CPU_SVC && c->pc==0x1004);
    mp_cpu expected;
    fixture saved;
    memcpy(&expected,c,sizeof expected);
    memcpy(&saved,f,sizeof saved);
    mp_darwin_result rc=mp_guestports_handle(p,pid,c,stop,code,window,f,&t);
    if (rc==MP_DARWIN_RESUME) expected.x[0]=c->x[0];
    else CHECK(!memcmp(f,&saved,sizeof saved)); /* no partial grant or writes */
    CHECK(!memcmp(c,&expected,sizeof expected));
    if (rc!=MP_DARWIN_INVALID) CHECK(t.raw_x16==c->x[16] && t.pc==0x1000);
    return rc;
}

static void init(fixture *f) {
    *f=(fixture){.base=BUFFER};
    CHECK(mp_guestinit_open(&f->c,&f->bus,KERNEL,CLIENT,0x1a103,0x1a203,14));
    CHECK(mp_guestinit_open(&f->s,&f->bus,KERNEL,SERVER,0xb0104,0xa0204,14));
    mp_guestinit *g[] = {&f->c,&f->s};
    for (unsigned i=0; i<2; ++i) for (unsigned pass=0; pass<2; ++pass) {
        mp_cpu c=regs(pass ? MP_GUESTINIT_REPLY_PORT : MP_GUESTINIT_TASK_SELF);
        mp_darwin_trap t;
        mp_cpu_stop stop=mp_cpu_run_mapped(&c,1,code,NULL,NULL,NULL);
        CHECK(stop==MP_CPU_SVC && mp_guestinit_handle(g[i],g[i]->self.task,&c,stop,code,f,&t)==MP_DARWIN_RESUME);
        CHECK(c.x[0]==(pass ? g[i]->reply.name : g[i]->self.name));
    }
    CHECK(mp_guestports_open_range(&f->server,&f->s,0x6303,16));
    CHECK(mp_guestports_open_range(&f->client,&f->c,0x6103,16));
}

static void call(fixture *f, mp_guestports *p, uint64_t sel,
                 uint64_t x1, uint64_t x2, uint64_t x3, uint32_t expected) {
    mp_cpu c=regs(sel);
    c.x[0]=p->task->self.name;
    c.x[1]=x1; c.x[2]=x2; c.x[3]=x3;
    mp_darwin_result rc=trap(f,p,p->task->self.task,&c);
    if (rc!=MP_DARWIN_RESUME || c.x[0]!=expected)
        fprintf(stderr, "Mach trap %#llx, name %#llx: status %d, %#llx (expected %u)\n",
                (unsigned long long)sel, (unsigned long long)x1, rc,
                (unsigned long long)c.x[0], expected);
    CHECK(rc==MP_DARWIN_RESUME && c.x[0]==expected);
}

static uint32_t make_service(fixture *f) {
    uint32_t name=f->server.first+f->server.issued*0x100u;
    call(f,&f->server,MP_GUESTPORTS_ALLOCATE,1,f->base,0,0);
    call(f,&f->server,MP_GUESTPORTS_INSERT,name,name,20,0);
    return name;
}

static mp_cpu request(fixture *f) {
    mp_cpu c=regs(MP_GUESTPORTS_MSG2);
    c.x[0]=f->base;
    c.x[1]=UINT64_C(0x200000003);
    c.x[2]=(UINT64_C(36)<<32)|0x1513;
    c.x[3]=((uint64_t)f->c.reply.name<<32)|f->c.self.name;
    c.x[4]=UINT64_C(3409)<<32;
    c.x[5]=(uint64_t)f->c.reply.name<<32;
    c.x[6]=sizeof f->bytes;
    memset(f->bytes,0xa5,sizeof f->bytes);
    for (unsigned i=0;i<3;++i) le(f->bytes+8*i,c.x[2+i],8);
    le(f->bytes+24,UINT64_C(1)<<32,8);
    le(f->bytes+32,4,4);
    return c;
}

static void denied(fixture *f) {
    mp_cpu c=request(f);
    CHECK(trap(f,&f->client,CLIENT,&c)==MP_DARWIN_UNSUPPORTED);
}

static void get(fixture *f, uint32_t name) {
    mp_cpu c=request(f);
    uint8_t expected[sizeof f->bytes];
    memset(expected,0,sizeof expected);
    expected[1]=0x12; expected[3]=0x80; expected[4]=REPLY;
    le(expected+12,f->c.reply.name,4);
    le(expected+20,3509,4);
    expected[24]=1;
    le(expected+28,name,4);
    expected[38]=17; expected[44]=TRAILER;
    memset(expected+REPLY+TRAILER,0xa5,sizeof expected-REPLY-TRAILER);
    CHECK(trap(f,&f->client,CLIENT,&c)==MP_DARWIN_RESUME && !c.x[0]);
    CHECK(!memcmp(f->bytes,expected,sizeof expected) &&
          mp_ipc_receive_ready(&f->bus,CLIENT,f->c.reply.port)==MP_IPC_EMPTY);
}

static void send(fixture *f, uint32_t expected) {
    mp_cpu c=regs(MP_GUESTPORTS_MSG2);
    c.x[0]=f->base;
    c.x[1]=UINT64_C(0x400000011);
    c.x[2]=(UINT64_C(24)<<32)|19;
    c.x[3]=ALIAS;
    c.x[4]=UINT64_C(991)<<32;
    for (unsigned i=0;i<3;++i) le(f->bytes+8*i,c.x[2+i],8);
    CHECK(trap(f,&f->client,CLIENT,&c)==MP_DARWIN_RESUME && c.x[0]==expected);
}

void mp_test_bootstrap(void) {
    fixture f;
    init(&f);
    denied(&f); /* default: not even a null reply for unconfigured RPC */
    const uint32_t name=make_service(&f);
    uint32_t old=f.server.names[0].port;
    CHECK(!mp_guestports_inherit_bootstrap(&f.client,0,&f.server,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,f.client.first,&f.server,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,f.c.self.name,&f.server,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,ALIAS,&f.client,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,ALIAS,&f.server,name+0x100) &&
          !mp_guestports_inherit_bootstrap(&f.client,ALIAS,NULL,0) &&
          !mp_guestports_inherit_bootstrap(&f.client,0,NULL,name));
    CHECK(mp_guestports_inherit_bootstrap(&f.client,ALIAS,&f.server,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,ALIAS+4,&f.server,name) &&
          !mp_guestports_inherit_bootstrap(&f.client,0,NULL,0));
    send(&f,0x10000003);
    CHECK(!f.client.remote_refs && mp_ipc_check_send(&f.bus,SERVER,old,CLIENT)==MP_IPC_DENIED);

    for (size_t bit=0;bit<REQ*8;++bit) {
        mp_cpu c=request(&f);
        f.bytes[bit/8]^=(uint8_t)(1u<<(bit%8));
        CHECK(trap(&f,&f.client,CLIENT,&c)==MP_DARWIN_UNSUPPORTED);
    }
    for (size_t reg=0;reg<8;++reg) if (reg!=6) for (unsigned bit=0;bit<64;++bit) {
        mp_cpu c=request(&f);
        c.x[reg]^=UINT64_C(1)<<bit;
        CHECK(trap(&f,&f.client,CLIENT,&c)==MP_DARWIN_UNSUPPORTED);
    }
    const uint64_t bad_size[] = {0,36,44,47,49,sizeof f.bytes+4,UINT64_C(1)<<32,UINT64_MAX};
    for (size_t i=0;i<sizeof bad_size/sizeof *bad_size;++i) {
        mp_cpu c=request(&f);
        c.x[6]=bad_size[i];
        CHECK(trap(&f,&f.client,CLIENT,&c)==MP_DARWIN_UNSUPPORTED);
    }
    mp_cpu foreign=request(&f);
    CHECK(trap(&f,&f.client,SERVER,&foreign)==MP_DARWIN_INVALID);
    f.ro=1; denied(&f); f.ro=0;
    f.base=UINT64_MAX-31; denied(&f); f.base=BUFFER;
    CHECK(mp_ipc_grant_send(&f.bus,KERNEL,f.c.reply.port,KERNEL)==MP_IPC_DENIED);
    CHECK(mp_ipc_grant_send(&f.bus,CLIENT,f.c.reply.port,SERVER)==MP_IPC_OK &&
          mp_ipc_send(&f.bus,SERVER,f.c.reply.port,NULL,0)==MP_IPC_OK);
    denied(&f); /* never consume pre-existing traffic to make room */
    size_t used=1;
    uint32_t sender=0;
    CHECK(mp_ipc_receive(&f.bus,CLIENT,f.c.reply.port,NULL,0,&used,&sender)==MP_IPC_OK &&
          sender==SERVER && !used);
    CHECK(mp_ipc_revoke_send(&f.bus,CLIENT,f.c.reply.port,SERVER)==MP_IPC_OK);
    CHECK(mp_ipc_revoke_send(&f.bus,KERNEL,f.c.self.port,CLIENT)==MP_IPC_OK);
    denied(&f);
    CHECK(mp_ipc_grant_send(&f.bus,KERNEL,f.c.self.port,CLIENT)==MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&f.bus,SERVER,old,CLIENT)==MP_IPC_OK);
    denied(&f); /* never adopt an unrelated grant */
    CHECK(mp_ipc_revoke_send(&f.bus,SERVER,old,CLIENT)==MP_IPC_OK);
    for (uint32_t i=1;i<MP_IPC_MAX_SENDERS;++i) CHECK(mp_ipc_grant_send(&f.bus,SERVER,old,i)==MP_IPC_OK);
    denied(&f); /* quota exhaustion leaves the request buffer intact */
    for (uint32_t i=1;i<MP_IPC_MAX_SENDERS;++i) CHECK(mp_ipc_revoke_send(&f.bus,SERVER,old,i)==MP_IPC_OK);
    get(&f,ALIAS);
    for (unsigned i=1;i<UINT8_MAX;++i) get(&f,ALIAS);
    CHECK(f.client.remote_refs==UINT8_MAX);
    denied(&f);
    send(&f,0);
    for (unsigned i=0;i<UINT8_MAX;++i) call(&f,&f.client,MP_GUESTPORTS_DEALLOC,ALIAS,0,0,0);
    CHECK(!f.client.remote_refs && f.client.receiver==&f.server);
    send(&f,0x10000003);
    get(&f,ALIAS); /* reacquire from the retained task bootstrap source */
    CHECK(mp_ipc_revoke_send(&f.bus,SERVER,old,CLIENT)==MP_IPC_OK);
    denied(&f);
    send(&f,0x10000003);
    call(&f,&f.server,MP_GUESTPORTS_MOD_REFS,name,1,UINT64_MAX,0);
    CHECK(!f.client.receiver && !f.server.sender && f.client.remote_refs==1);
    call(&f,&f.client,MP_GUESTPORTS_DEALLOC,ALIAS,0,0,0);
    denied(&f);
    CHECK(make_service(&f)!=name && f.server.names[1].port!=old);
    send(&f,0x10000003);
    mp_guestports_close(&f.client);
    mp_guestports_close(&f.server);
    mp_guestinit_close(&f.c);
    mp_guestinit_close(&f.s);
    for (size_t i=0;i<MP_IPC_MAX_PORTS;++i) CHECK(!f.bus.ports[i].id);

    init(&f);
    CHECK(mp_guestports_inherit_bootstrap(&f.client,0,NULL,0));
    get(&f,0);
    get(&f,0);
    CHECK(!f.client.remote_refs && !f.client.receiver);
    mp_guestports_close(&f.client);
    mp_guestports_close(&f.server);
    mp_guestinit_close(&f.c);
    mp_guestinit_close(&f.s);
    for (size_t i=0;i<MP_IPC_MAX_PORTS;++i) CHECK(!f.bus.ports[i].id);
    puts("PASS: task bootstrap copyout, exact null reply, preserve grant on valid copies only; "
         "736 one-bit ABI refusals, grant limits, revocation and stale-destination controls");
}
