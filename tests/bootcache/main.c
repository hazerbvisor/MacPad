#include "../../bootroute/mp_bootroute.h"
#include "../../cachemap/test_fixture.h"
#ifdef MP_BOOTCACHE_REPLAY
#include "../../jitreplay/mp_replay.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIR "/Examples/Caches"
#define MAIN DIR "/Cache64a"
#define STACK UINT64_C(0x700000000)
enum { CAP = 1024*1024, PAGE = 16384, FILES = MP_CACHEMAP_FIXTURE_FILES,
       BYTES = MP_CACHEMAP_FIXTURE_BYTES, RESTART = 4 * PAGE + 256 };
static uint8_t input[BYTES], reference[BYTES];

typedef struct { uint8_t *data; size_t size; } file;

static file load(const char *path) {
    FILE *f = fopen(path, "rb");
    file a = {malloc(CAP), 0};
    if (!a.data || !f) exit(1);
    a.size = fread(a.data, 1, CAP, f);
    if (!a.size || a.size >= CAP || !feof(f) || ferror(f) || fclose(f)) exit(1);
    return a;
}

enum mode {
    GOOD, PORTS, NO_MAP, EARLY, STALE, NO_PROT, LIVE_DIR, SECOND_MAP,
    NO_CALL, NOT_ENTRY, BR_ONLY, BAD_RET, CACHE_STACK, CACHE_SVC, INTERRUPT, MODES
};

static void word(uint8_t *p, uint32_t w) {
    for (unsigned j=0; j<4; ++j) p[j] = (uint8_t)(w >> (8*j));
}

/* Change only our source-built code, on a private input before mapping. */
static int edit(file image, uint64_t slide, enum mode m) {
    static const uint32_t changes[][2] = {
        [EARLY] = {0xd2801670, 0xd2804310},      /* trace -> 536 */
        [NO_PROT] = {0xa9021ebf, 0xa9027ebf},    /* clear mapping permissions */
        [LIVE_DIR] = {0xd28000d0, 0x14000003},   /* skip last close */
        [SECOND_MAP] = {0xd28024d0, 0xd2804310}, /* map twice */
        [NO_CALL] = {0xd63f0180, 0xd2800540},    /* fabricate a success, no call */
        [NOT_ENTRY] = {0xf940412c, 0xf9403d2c},  /* call header, not entry */
        [BR_ONLY] = {0xd63f0180, 0xd61f0180}     /* no guest link */
    };
    if (m > BR_ONLY || !changes[m][0]) return 1;
    mp_image l;
    if (!mp_image_open_bootstrap(&l, image.data, image.size, slide)) return 0;
    const size_t first = (size_t)(l.text_addr - l.base), last = first + (size_t)l.text_size;
    mp_image_close(&l);
    unsigned hits = 0;
    for (size_t i = first; i+4 <= last; i += 4) {
        uint32_t value = 0;
        for (unsigned j=0; j<4; ++j) value |= (uint32_t)image.data[i+j] << (8*j);
        if (value != changes[m][0]) continue;
        ++hits;
        if ((m == LIVE_DIR && hits == 1) || (m == SECOND_MAP && hits == 2)) continue;
        word(image.data + i, changes[m][1]);
    }
    return hits == (m == LIVE_DIR || m == SECOND_MAP ? 2u : 1u);
}

static int capture(void *ctx, mp_cpu *cpu, const uint8_t *p, size_t n) {
    (void)ctx;
    (void)cpu;
    for (size_t i=0; i<n; ++i) printf("%02x", (unsigned)p[i]);
    putchar('\n');
    return 0;
}

static mp_cpu run(file app, file loader, uint64_t slide, uint64_t cache_slide,
                  enum mode m, size_t budget, mp_cpu_backend backend, void *ctx) {
    const char *args[] = {"mp-probe", "7", NULL};
    const char *env[] = {"MACPAD_PROBE=1", NULL};
    const char *apple[] = {"executable_path=/mp-probe", NULL};
    uint8_t stack[4*PAGE];
    mp_startup_t startup;
    mp_image a = {0}, l = {0};
    mp_ipc_t bus = {0};
    mp_bootroute r = {0};
    unsigned n = 0, calls = 0, returns = 0, transfers = 0, services = 0;
#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "bootcache: mode %d line %d, services %u+%u pc=%#llx reason=%d " \
            "X0=%#llx X16=%#llx: %s\n", (int)m, __LINE__, n, services, \
            (unsigned long long)r.event.pc, (int)r.event.reason, \
            (unsigned long long)r.cpu.x[0], (unsigned long long)r.cpu.x[16], #test); \
    exit(1); } } while (0)
    CHECK(edit(loader, slide, m));
    CHECK(mp_image_open(&a, app.data, app.size, 0) &&
          mp_image_open_bootstrap(&l, loader.data, loader.size, slide));
    mp_image_seal(&a);
    CHECK(mp_startup_build(stack, sizeof stack, STACK, a.base, args, env, apple, &startup));
    mp_cachemeta_file members[FILES], refs[FILES];
    mp_cachemap_fixture(input, members);
    mp_cachemap_fixture(reference, refs);
    if (m == STALE) input[RESTART] ^= 1;
    /* These three distinct authored negative programs are independently
     * expected by their test. A mismatched input is the STALE case above. */
    if (m == BAD_RET || m == CACHE_STACK || m == CACHE_SVC) {
        const uint32_t op = m == BAD_RET ? 0xd61f03c0u : m == CACHE_STACK ? 0xb94003edu : 0xd4001001u;
        const unsigned offset = RESTART + (m == BAD_RET ? 14 * 4 : 0);
        word(input + offset, op);
        word(reference + offset, op);
    }
    mp_cachemap_pin pin = mp_cachemap_fixture_pin(refs, cache_slide);
    const mp_guestfs_file_t files[] = {
        {1, MAIN, members[0].bytes, members[0].size},
        {1, MAIN ".01", members[1].bytes, members[1].size},
        {1, MAIN ".02", members[2].bytes, members[2].size}
    };
    mp_bootroute_config c = {
        .app=&a, .loader=&l, .bus=&bus, .stack=stack, .stack_size=sizeof stack,
        .stack_base=STACK, .sp=startup.sp, .empty_base=pin.start, .empty_size=pin.size,
        .absolute=UINT64_C(0x1fffffff0), .sleep=64,
        .pid=1, .kernel=91, .self_name=0x103, .reply_name=0x203,
        .file_directory=DIR, .files=files, .file_count=FILES, .cache_pin=&pin
    };
    mp_bootroute_config bad = c;
    bad.empty_size -= PAGE;
    CHECK(!mp_bootroute_open(&r, &bad));
    bad = c;
    bad.empty_base += PAGE;
    CHECK(!mp_bootroute_open(&r, &bad));
    bad = c;
    --bad.file_count;
    CHECK(!mp_bootroute_open(&r, &bad));
    if (m == NO_MAP) c.cache_pin = NULL;
    CHECK(mp_bootroute_open(&r, &c) && !r.cache.map);
    const uint32_t port_name = cache_slide ? 0xa0010907u : 0x703u;
    if (m == PORTS) CHECK(mp_guestports_open(&r.endpoints, &r.ports, port_name));
    const uint64_t seq[] = {
        MP_CLOCKPAGE_ABSTIME, 179, MP_GUESTINIT_TASK_SELF, MP_GUESTINIT_REPLY_PORT,
        294, 5, 463, 153, 463, 153, 463, 153, 536, 6, 6, 6, 6, 294, 74
    };
    for (unsigned steps = 0; !r.stopped && steps < 4096; ++steps) {
        const mp_bootroute_event *e = mp_bootroute_next(&r, budget, backend, ctx);
        CHECK(e);
        if (e->reason == MP_ROUTE_LIMIT) continue;
        if (e->reason == MP_ROUTE_CACHE_CALL) {
            CHECK(n == 18 && !calls && !returns && !r.entered && !l.sealed && !r.files.owner &&
                  r.cache.phase == MP_CACHE_ACTIVE && e->pc == r.cache.info.loader.entry_va &&
                  r.cpu.x[11] == cache_slide && r.cpu.x[12] == e->pc &&
                  r.cpu.x[30] == r.cache.link && r.cpu.sp == r.cache.sp);
            ++calls;
            continue;
        }
        if (e->reason == MP_ROUTE_CACHE_RETURN) {
            const uint8_t want[8] = {42};
            uint8_t actual[8];
            CHECK(n == 18 && calls == 1 && !returns && !r.entered && !l.sealed &&
                  r.cache.phase == MP_CACHE_RETURNED && e->pc == r.cache.link &&
                  r.cpu.x[0] == 42 && r.cpu.x[13] == r.cache.info.image_va &&
                  mp_cachemap_read(r.cache.map, pin.start + 8*PAGE, actual, 8) &&
                  !memcmp(want, actual, 8));
            ++returns;
            continue;
        }
        if (e->reason == MP_ROUTE_HANDOFF) {
            CHECK(!transfers && !e->app && r.entered && calls == 1 && returns == 1 &&
                  n == 19 && l.sealed && !r.cache.map && !r.files.owner &&
                  e->pc == a.entry && r.cpu.pc == a.entry && r.cpu.sp == startup.sp);
            ++transfers;
            continue;
        }
        if (e->reason != MP_ROUTE_RESUME && e->reason != MP_ROUTE_EXITED) break;
        CHECK(e->trap.pc == e->pc && e->selector == e->trap.raw_x16 &&
              r.cpu.pc == e->trap.resume_pc && e->pc + 4 == r.cpu.pc);
        if (e->app) {
            CHECK(transfers == 1 && !r.cache.map && n == 19);
            ++services;
            continue;
        }
        CHECK(n < sizeof seq / sizeof *seq && e->selector == seq[n]);
        ++n;
        if (n == 5) CHECK(r.cache_miss && r.cpu.x[0] == 12 && (r.cpu.nzcv & 0x20000000u));
        if (n == 8 || n == 10 || n == 12) CHECK(r.cpu.x[0] == PAGE && !r.cache.map);
        if (n == 13) {
            CHECK(!r.cpu.x[0] && r.cache.map && !r.services.region_empty && !l.sealed);
            if (m == INTERRUPT) break;
        }
        if (n == 18) CHECK(!r.cpu.x[0] && !r.files.owner && r.cache.phase == MP_CACHE_READY);
        if (n == 19) CHECK(returns == 1 && !r.cpu.x[0] && l.sealed && r.protection.seal_pc == e->pc);
    }
    if (m == INTERRUPT) CHECK(!r.stopped && n == 13 && r.cache.map && r.files.owner);
    else CHECK(r.stopped && !r.cache.map && !r.files.owner);
    if (m == GOOD || m == PORTS) {
        CHECK(r.event.reason == MP_ROUTE_EXITED && transfers == 1 && r.process.exited &&
              services == (m == PORTS ? 39u : 2u) && r.process.status == 42 &&
              !r.process.err.size && r.process.out.size == 1 &&
              r.process.out.bytes[0] == (m == PORTS ? (uint8_t)('7' + port_name + 4) : '7'));
        if (m == PORTS) {
            uint8_t byte;
            size_t done;
            CHECK(r.endpoints.count == 4 && !r.endpoints.member_of[0] &&
                  r.endpoints.member_of[3] == r.endpoints.names[1].name &&
                  mp_ipc_receive_ready(&bus, 1, r.endpoints.names[3].port) == MP_IPC_EMPTY &&
                  mp_ipc_receive(&bus, 1, r.endpoints.names[0].port, &byte, 1, &done, NULL)
                    == MP_IPC_EMPTY);
        }
    } else {
        CHECK(!r.entered && !transfers && !returns && !l.sealed && !r.process.out.size);
        CHECK(calls == (m == BAD_RET || m == CACHE_STACK || m == CACHE_SVC));
        switch (m) {
        case EARLY: case NO_MAP: case NO_PROT: case STALE: case SECOND_MAP:
            CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE && r.event.selector == 536 &&
                  n == (m == EARLY ? 1u : m == SECOND_MAP ? 17u : 12u));
            break;
        case LIVE_DIR: case CACHE_SVC: case NO_CALL:
            CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE &&
                  r.event.selector == (m == NO_CALL ? 74u : 294u) &&
                  n == (m == LIVE_DIR ? 16u : 18u));
            break;
        case NOT_ENTRY: case BR_ONLY: case BAD_RET: case CACHE_STACK:
            CHECK(n == 18 && r.event.reason == MP_ROUTE_FAULT &&
                  r.event.denied == (m == CACHE_STACK ? MP_ROUTE_READ : MP_ROUTE_FETCH));
            break;
        case INTERRUPT: break;
        default: CHECK(0);
        }
    }
    mp_cpu final = r.cpu;
    mp_bootroute_close(&r);
    CHECK(!r.cache.map && !r.files.owner && !mp_bootroute_next(&r, 1, NULL, NULL));
    for (size_t j = 0; j < MP_IPC_MAX_PORTS; ++j) CHECK(!bus.ports[j].id);
    mp_image_close(&a);
    mp_image_close(&l);
    return final;
#undef CHECK
}

int main(int argc, char **argv) {
    const int emit = argc == 7 && !strcmp(argv[1], "--capture");
    if (emit) ++argv;
    else if (argc != 6) return 2;
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t slide = i ? UINT64_C(0x310000000) : UINT64_C(0x300000000);
        for (enum mode m = GOOD; m < MODES; ++m) {
            if (emit && m > PORTS) continue;
            file app = load(argv[m == PORTS ? 3 : 1+i]), loader = load(argv[4+i]);
            if (emit) run(app, loader, slide, i*PAGE, m, 2048, capture, NULL);
            else {
                mp_cpu a = run(app, loader, slide, i*PAGE, m, 1, NULL, NULL);
                if (m == GOOD || m == PORTS) {
#ifdef MP_BOOTCACHE_REPLAY
                    mp_replay_stats stats = {0};
                    mp_cpu b = run(app, loader, slide, i*PAGE, m, 2048, mp_replay_backend, &stats);
                    if (!stats.accepted || stats.declined) return 1;
                    printf("bootcache: layout %u app %d translated %zu arithmetic blocks, no misses\n",
                           i, (int)m, stats.accepted);
#else
                    mp_cpu b = run(app, loader, slide, i*PAGE, m, 71, NULL, NULL);
#endif
                    if (a.pc != b.pc || a.sp != b.sp || a.nzcv != b.nzcv ||
                        memcmp(a.x, b.x, sizeof a.x)) return 1;
                }
            }
            free(app.data);
            free(loader.data);
        }
    }
    if (!emit) puts("bootcache: linked guest miss -> 536 -> 294 -> cached call and return -> "
                    "seal -> LC_MAIN -> stream/ports -> exit 42; 8 positives, 26 controls");
    return 0;
}
