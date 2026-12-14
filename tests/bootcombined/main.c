#include "../../bootroute/mp_bootroute.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t *bytes; size_t size; } file;
enum { CAP = 1024*1024 };
static int load(const char *path, file *f) {
    FILE *input = fopen(path, "rb");
    if (!input) return 0;
    f->bytes = malloc(CAP);
    if (f->bytes) f->size = fread(f->bytes, 1, CAP, input);
    int ok = f->size && f->size < CAP && feof(input) && !ferror(input);
    fclose(input);
    return ok;
}

static int fallback(void *context, mp_cpu *cpu, const uint8_t *code, size_t n) {
    (void)cpu;
    (void)code;
    if (n > 4) ++*(unsigned *)context;
    return 0; /* Exercise lookahead without running emitted bytes. */
}

enum mode {
    SINGLE, BLOCK, NO_CACHE, PREPATCH, FORMAT_12, APP_AT_4K, APP_AT_16K,
    UNKNOWN_CODE, BAD_READ, BAD_STORE,
    APP_FROM_LOADER, LOADER_FROM_APP, BAD_ARGS, NO_SEAL, SKIP_SLOT, MODE_COUNT
};

static void put64(uint8_t *p, uint64_t value) {
    for (unsigned j=0; j<8; ++j) p[j] = (uint8_t)(value >> (8*j));
}

static int check(file app, file loader, uint64_t slide, enum mode mode) {
    const char *args[] = {"mp-probe", "7", NULL};
    const char *env[] = {"MACPAD_PROBE=1", NULL};
    const char *apple[] = {"executable_path=/mp-probe", NULL};
    uint8_t stack[16384];
    mp_startup_t startup;
    mp_image a = {0}, l = {0};
    mp_ipc_t bus = {0};
    mp_bootroute r = {0};
    unsigned blocks = 0, n = 0, transfers = 0;
    int ok = 0;
#define REQUIRE(test) do { if (!(test)) { \
    fprintf(stderr, "bootroute: mode=%d line=%d services=%u reason=%d pc=%#llx\n", \
        (int)mode, __LINE__, n, (int)r.event.reason, (unsigned long long)r.event.pc); \
    goto done; } } while (0)
    REQUIRE(mp_image_open(&a, app.bytes, app.size, 0) &&
            mp_image_open_bootstrap(&l, loader.bytes, loader.size, slide));
    if (mode == APP_AT_4K || mode == APP_AT_16K)
        REQUIRE(a.entry == a.text_addr && a.entry - a.base ==
                (mode == APP_AT_4K ? 4096u : 16384u));
    const uint64_t base = UINT64_C(0x700000000);
    REQUIRE(mp_startup_build(stack, sizeof stack, base, a.base, args, env, apple, &startup));
    mp_bootroute_config c = {
        .app=&a, .loader=&l, .bus=&bus, .stack=stack,
        .stack_size=sizeof stack, .stack_base=base, .sp=startup.sp,
        .empty_base=UINT64_C(0x180000000), .empty_size=0x4000,
        .absolute=UINT64_C(0x1fffffff0), .sleep=64,
        .pid=73, .kernel=91, .self_name=0x103, .reply_name=0x203
    };
    REQUIRE(!mp_bootroute_open(&r, &c));
    mp_image_seal(&a);
    if (mode == PREPATCH || mode == FORMAT_12) {
        mp_chain_inventory inv;
        REQUIRE(mp_chain_inventory_read(&l, &inv) && inv.count == 2 &&
                inv.pointer_format == 2 && l.base == slide && l.chained.size == 80);
        const uint64_t first = inv.slots[0].slot_offset;
        if (mode == PREPATCH) {
            uint8_t resolved[8];
            put64(resolved, l.base + inv.slots[0].target_offset);
            REQUIRE(mp_image_write(&l, l.base + first, resolved, 8));
        } else {
            /* Only our own zero-preferred-base fixture. Retain both targets
             * and convert the hop to 8-byte units. Even an all-plain chain
             * marked USERLAND24 does not belong to the plain execution path. */
            const uint64_t next = (inv.slots[1].slot_offset - first) / 8;
            const size_t fmt = l.chained.offset + 32 + 24 + 6;
            REQUIRE(l.segments[1].fileoff == l.segments[1].vmaddr - l.base &&
                    first <= loader.size - 8 && next && next < 2048 && loader.bytes[fmt] == 2);
            mp_image_close(&l);
            loader.bytes[fmt] = 12;
            put64(loader.bytes + first, inv.slots[0].target_offset | (next << 51));
            REQUIRE(mp_image_open_bootstrap(&l, loader.bytes, loader.size, slide));
        }
        REQUIRE(!mp_bootroute_open(&r, &c) && !r.cpu.pc && !r.protection.image &&
                !r.ports.bus && !l.sealed && !mp_bootroute_next(&r, 1, NULL, NULL));
        ok = 1;
        goto done;
    }
    mp_bootroute_config bad = c;
    const uint64_t forbidden[] = {0, base, 0x4000, l.base, a.base, MP_CLOCKPAGE_BASE,
                                  MP_GUESTINIT_RO, UINT64_MAX - 16383, base+3};
    for (size_t k=0; k<sizeof forbidden/sizeof forbidden[0]; ++k) {
        bad.empty_base = forbidden[k];
        REQUIRE(!mp_bootroute_open(&r, &bad));
    }
    bad = c;
    bad.sp += 16;
    REQUIRE(!mp_bootroute_open(&r, &bad));
    bad = c;
    bad.absolute = UINT64_MAX;
    REQUIRE(!mp_bootroute_open(&r, &bad));
    if (mode == NO_CACHE) c.empty_base = c.empty_size = 0;
    REQUIRE(mp_bootroute_open(&r, &c) && !mp_bootroute_next(&r, 0, NULL, NULL) &&
            r.cpu.pc == l.entry && r.cpu.sp == startup.sp);
    static const uint64_t expected[] = {
        MP_CLOCKPAGE_ABSTIME, 179, MP_GUESTINIT_TASK_SELF, MP_GUESTINIT_REPLY_PORT,
        294, 74, 4, 1
    };
    for (int i=0; i<2048 && !r.stopped; ++i) {
        const mp_bootroute_event *e = mp_bootroute_next(&r, mode==SINGLE ? 1 : 1024,
                                                         mode==SINGLE ? NULL : fallback, &blocks);
        REQUIRE(e);
        if (e->reason == MP_ROUTE_LIMIT) {
            REQUIRE(e->pc == r.cpu.pc && mode == SINGLE);
            continue;
        }
        if (e->reason == MP_ROUTE_HANDOFF) {
            REQUIRE(!e->app && !transfers && n==6 && r.entered && l.sealed &&
                    e->pc == a.entry && r.cpu.pc == a.entry && r.cpu.sp == startup.sp);
            ++transfers;
            continue;
        }
        if (e->reason != MP_ROUTE_RESUME && e->reason != MP_ROUTE_EXITED) break;
        REQUIRE(n < sizeof expected/sizeof expected[0] && e->trap.raw_x16 == expected[n] &&
                e->selector == expected[n] &&
                e->trap.pc == e->pc && e->trap.resume_pc == e->pc+4 && r.cpu.pc == e->pc+4 &&
                e->app == (n>=6) && (n==7) == (e->reason == MP_ROUTE_EXITED));
        switch (n++) {
        case 0: REQUIRE(r.cpu.x[0] == c.absolute && !r.services.count); break;
        case 1: REQUIRE(r.services.count == 1 && r.services.events[0].code == 0x1f070034 &&
                        r.services.events[0].ticks == c.absolute &&
                        r.cpu.x[19] == c.absolute+c.sleep && !r.protection.store_pc[0]); break;
        case 2: REQUIRE(r.cpu.x[0] == c.self_name && r.ports.self.port && !r.ports.reply.port &&
                        r.protection.store_pc[0] && (mode==SKIP_SLOT || r.protection.store_pc[1])); break;
        case 3: REQUIRE(r.cpu.x[0] == c.reply_name && r.ports.reply.port); break;
        case 4: REQUIRE(r.cpu.x[0] == 12 && (r.cpu.nzcv & 0x20000000u) && !l.sealed &&
                        r.cpu.x[25] == 14 && r.cpu.x[26] == 14); break;
        case 5: REQUIRE(l.sealed && e->pc == r.protection.seal_pc &&
                        !(r.cpu.nzcv & 0x20000000u) && !r.cpu.x[0]); break;
        case 6: REQUIRE(r.process.out.size == 1 && r.process.out.bytes[0] == '7'); break;
        case 7: REQUIRE(r.process.exited && r.process.status == 42 && !r.process.err.size); break;
        }
    }
    REQUIRE(r.stopped && (mode == SINGLE || mode == UNKNOWN_CODE || blocks));
    mp_bootroute_event e;
    mp_cpu saved;
    memcpy(&e, &r.event, sizeof e);
    memcpy(&saved, &r.cpu, sizeof saved);
    REQUIRE(mp_bootroute_next(&r, 100, NULL, NULL) == &r.event &&
            !memcmp(&saved, &r.cpu, sizeof saved) && !memcmp(&e, &r.event, sizeof e));
    switch (mode) {
    case SINGLE:
    case BLOCK:
    case APP_AT_4K:
        REQUIRE(n==8 && transfers==1 && e.reason==MP_ROUTE_EXITED);
        break;
    case APP_AT_16K:
        REQUIRE(n==6 && !transfers && !r.entered && l.sealed &&
                e.reason==MP_ROUTE_RETURN && r.cpu.x[0]==64 && !r.process.out.size);
        break;
    case NO_CACHE:
        REQUIRE(n==4 && e.reason==MP_ROUTE_UNSUPPORTED_SERVICE &&
                e.trap.raw_x16==294 && !l.sealed && !r.entered);
        break;
    case UNKNOWN_CODE:
        REQUIRE(n==0 && e.reason==MP_ROUTE_UNSUPPORTED_INSN && e.pc==l.entry);
        break;
    case BAD_READ:
        REQUIRE(n==0 && e.reason==MP_ROUTE_FAULT && e.denied==MP_ROUTE_READ &&
                e.address==MP_CLOCKPAGE_BASE+0x92 && e.size==1);
        break;
    case BAD_STORE:
        REQUIRE(n==6 && e.reason==MP_ROUTE_FAULT && e.denied==MP_ROUTE_WRITE &&
                e.address==l.base+r.protection.expected.slots[0].slot_offset &&
                e.size==8 && l.sealed && !r.entered);
        break;
    case APP_FROM_LOADER:
    case LOADER_FROM_APP:
        REQUIRE(n==(mode==APP_FROM_LOADER ? 1u : 6u) && e.reason==MP_ROUTE_UNSUPPORTED_SERVICE &&
                e.trap.raw_x16==(mode==APP_FROM_LOADER ? 1u : 179u) && !r.process.exited);
        break;
    case BAD_ARGS:
    case NO_SEAL:
        REQUIRE(n==(mode==NO_SEAL ? 5u : 6u) && e.reason==MP_ROUTE_BAD_HANDOFF &&
                e.pc==a.entry && !r.entered && l.sealed==(mode==BAD_ARGS));
        break;
    case SKIP_SLOT:
        REQUIRE(n==5 && e.reason==MP_ROUTE_UNSUPPORTED_SERVICE && e.trap.raw_x16==74 &&
                !r.protection.store_pc[1] && !l.sealed && !r.entered);
        break;
    default: goto done;
    }
    if (e.reason == MP_ROUTE_UNSUPPORTED_SERVICE)
        REQUIRE(e.trap.pc == e.pc && e.selector == e.trap.raw_x16 &&
                e.trap.resume_pc == r.cpu.pc && e.pc+4 == r.cpu.pc);
    mp_bootroute_close(&r);
    REQUIRE(!mp_bootroute_next(&r, 1, NULL, NULL));
    for (size_t j=0; j<MP_IPC_MAX_PORTS; ++j) REQUIRE(!bus.ports[j].id);
    ok = 1;
done:
    mp_bootroute_close(&r);
    mp_image_close(&l);
    mp_image_close(&a);
    return ok;
#undef REQUIRE
}

/* Edit one unique word in our own pre-map fixture text only. */
static int mutate(file input, enum mode mode, uint64_t slide) {
    if (mode < UNKNOWN_CODE) return 1;
    static const uint32_t change[][2] = {
        [UNKNOWN_CODE] = {0xa9402be9, 0},             /* invalid entry */
        [BAD_READ] = {0x3942452a, 0x3942492a},        /* adjacent field */
        [BAD_STORE] = {0x0b070000, 0xf900003f},       /* STR XZR,[X1] */
        [APP_FROM_LOADER] = {0xd2801670, 0xd2800030}, /* BSD exit */
        [LOADER_FROM_APP] = {0xd2800090, 0xd2801670}, /* BSD trace */
        [BAD_ARGS] = {0x9100e3e3, 0x9100c3e3},        /* apple -= 8 */
        [NO_SEAL] = {0xaa1303e0, 0x14000009},         /* skip protection */
        [SKIP_SLOT] = {0xf9000064, 0xd503201f}        /* NOP second store */
    };
    mp_image image;
    if (!(mode==LOADER_FROM_APP ? mp_image_open(&image, input.bytes, input.size, 0) :
          mp_image_open_bootstrap(&image, input.bytes, input.size, slide))) return 0;
    const size_t off = (size_t)(image.text_addr - image.base);
    const size_t size = (size_t)image.text_size;
    mp_image_close(&image);
    unsigned matches = 0;
    for (size_t i=off; i+4<=off+size; i+=4) {
        uint32_t word = 0;
        for (unsigned j=0; j<4; ++j) word |= (uint32_t)input.bytes[i+j] << (8*j);
        if (word != change[mode][0]) continue;
        for (unsigned j=0; j<4; ++j) input.bytes[i+j] = (uint8_t)(change[mode][1] >> (8*j));
        ++matches;
    }
    return matches == 1;
}

void mp_test_lifecycle(void);
void mp_test_bootstrap(void);
void mp_test_bootstrap_route(const uint8_t *, size_t, const uint8_t *, size_t, uint64_t);
void mp_test_peers(const uint8_t *, size_t, const uint8_t *, size_t, uint64_t);
void mp_test_files(uint8_t *, size_t, uint8_t *, size_t, uint64_t);

void mp_test_ports(const uint8_t *, size_t, const uint8_t *, size_t,
                   const uint8_t *, size_t, uint8_t *, size_t, uint64_t);

int main(int argc, char **argv) {
    if (argc != 14) return 2;
    mp_test_lifecycle();
    mp_test_bootstrap();
    for (int layout=0; layout<2; ++layout) {
        const uint64_t slide = layout ? UINT64_C(0x310000000) : UINT64_C(0x300000000);
        file p={0}, events={0}, reset={0}, peers={0}, bootstrap={0}, loader_input={0};
        if (!load(argv[9], &p) || !load(argv[10], &events) ||
            !load(argv[11], &reset) || !load(argv[12], &peers) || !load(argv[13], &bootstrap) ||
            !load(argv[3+layout], &loader_input)) return 1;
        mp_test_ports(p.bytes, p.size, events.bytes, events.size,
                      reset.bytes, reset.size, loader_input.bytes, loader_input.size, slide);
        mp_test_peers(peers.bytes, peers.size, loader_input.bytes, loader_input.size, slide);
        mp_test_bootstrap_route(bootstrap.bytes, bootstrap.size, loader_input.bytes, loader_input.size, slide);
        free(bootstrap.bytes);
        free(peers.bytes);
        free(p.bytes);
        free(events.bytes);
        free(reset.bytes);
        free(loader_input.bytes);
        for (enum mode m=SINGLE; m<MODE_COUNT; ++m) {
            file a={0}, l={0};
            int app = m==APP_AT_4K ? 5 : m==APP_AT_16K ? 6 : 1+layout;
            int ok = load(argv[app], &a) && load(argv[3+layout], &l) &&
                     mutate(m==LOADER_FROM_APP ? a : l, m, slide) && check(a,l,slide,m);
            free(a.bytes);
            free(l.bytes);
            if (!ok) { fprintf(stderr, "layout=%d mode=%d\n", layout, (int)m); return 1; }
        }
        file app={0}, loader={0};
        if (!load(argv[1+layout], &app) || !load(argv[7+layout], &loader)) return 1;
        mp_test_files(app.bytes, app.size, loader.bytes, loader.size, slide);
        free(app.bytes);
        free(loader.bytes);
    }
    puts("PASS: two linked guest routes, two request/response pairs and five controls per layout and slice size");
    puts("PASS: 16 guest service resets per run, two layouts and two slice sizes; stale names refused");
    puts("PASS: virtual kqueue, in-place receipts and non-consuming Mach-port set polls; "
         "two layouts and six event controls each");
    puts("PASS: guest receive rights, MAKE_SEND, port-set moves and mach_msg2 FIFO; two layouts and 16 controls each");
    puts("PASS: same guest loader reads two 16 KiB synthetic headers after a cache miss, "
         "seals, enters LC_MAIN and exits 42; two layouts, six positives and 14 stop controls");
    puts("PASS: one guest clock/trace, rebase, Mach rights, cache miss, seal, "
         "LC_MAIN and write/exit path; two layouts and nine stop controls each; "
         "prepatched and format-12 loaders denied; LC_MAIN +0x1000 accepted, +0x4000 denied");
    return 0;
}
