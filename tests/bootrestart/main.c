#include "../../boottrace/mp_bootstop.h"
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
       BYTES = MP_CACHEMAP_FIXTURE_BYTES, HEADER = 4 * PAGE, RESTART = HEADER + 256 };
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

static const uint8_t cached[] = {
#include "input.inc"
};
static const uint8_t pinned[] = {
#include "trusted.inc"
};
_Static_assert(sizeof cached == sizeof pinned && sizeof cached <= PAGE-256, "cache code");

enum mode {
    GOOD, PORTS, EVENTS, VIEW, INTERRUPT, NO_REFERENCE, STALE_CACHE, UUID_LO, UUID_HI,
    WRONG_ID, WRONG_SP, WRONG_ARG, WRONG_DISK, WRONG_BASE, WRONG_PC, WRONG_TIME, LINK,
    READ_DISK, READ_OLD_STACK, WRITE_STACK, RETURN_DISK, CACHE_SVC,
    CACHE_UNDEFINED, APP_LINK, APP_ARG, NO_VIEW, STOP_VIEW, WRITE_CONFIG, WRITE_RW,
    GAP, REENTER, REMAP, MODES
};

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i=0; i<n; ++i) p[i] = (uint8_t)(value >> (i*8));
}

static uint32_t word(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

/* Distinct authored programs; change our two disjoint inputs before mapping
 * so each negative control exercises just its own transition invariant. */
static int variant(file disk, uint64_t slide, enum mode m) {
    static const struct { unsigned back; uint32_t was, now; } change[] = {
        [WRONG_ID]   = {9, 0xeb1b02bf, 0xeb1502bf}, /* omit second half comparison */
        [WRONG_SP]   = {1, 0x9100001f, 0xd503201f}, /* retain scratch frame */
        [WRONG_ARG]  = {6, 0x91402000, 0x91401c00}, /* change restored SP and X0 together */
        [WRONG_DISK] = {5, 0xaa1303e1, 0xaa0903e1},
        [WRONG_BASE] = {4, 0xaa0903e2, 0xaa1303e2},
        [WRONG_PC]   = {3, 0xaa0c03e3, 0xaa0903e3},
        [WRONG_TIME] = {2, 0xf94007e4, 0xd2800004},
        [LINK]       = {0, 0xd61f0060, 0xd63f0060}
    };
    if (m < WRONG_ID || m > LINK) return 1;
    mp_image l = {0};
    if (!mp_image_open_bootstrap(&l, disk.data, disk.size, slide)) return 0;
    const size_t first = (size_t)(l.text_addr - l.base), last = first + (size_t)l.text_size;
    mp_image_close(&l);
    unsigned hits = 0;
    for (size_t i=first+36; i+4<=last; i+=4) {
        if (word(disk.data + i) != 0xd61f0060u) continue;
        uint8_t *target = disk.data + i - change[m].back * 4;
        if (word(target) != change[m].was) return 0;
        put(target, change[m].now, 4);
        ++hits;
    }
    return hits == 1;
}

/* Each control changes only the private source-built app and its independent
 * expectation. The loader and the previously validated cache stay identical. */
static int view_variant(file app, enum mode m) {
    if (m < WRITE_CONFIG) return 1;
    mp_image a = {0};
    if (!mp_image_open(&a, app.data, app.size, 0)) return 0;
    const size_t first = (size_t)(a.text_addr-a.base), last = first+(size_t)a.text_size;
    mp_image_close(&a);
    unsigned hits = 0;
    for (size_t i=first; i+8<=last; i+=4) {
        uint8_t *p = app.data+i;
        if (word(p) != 0xaa1503e0 || word(p+4) != 0xd28024d0) continue;
        ++hits;
        switch (m) {
        case WRITE_CONFIG: put(p, 0xf90002bf, 4); break; /* STR XZR,[X21] */
        case WRITE_RW:
            put(p, 0x91408275, 4); /* ADD X21,X19,#32,LSL #12 */
            put(p+4, 0xf90002bf, 4);
            break;
        case GAP: put(p, 0xf9600269, 4); break; /* LDR X9,[X19,#16384] */
        case REENTER: put(p, 0xd61f0320, 4); break; /* BR X25 */
        case REMAP: put(p+4, 0xd2804310, 4); break; /* 536 */
        default: return 0;
        }
    }
    return hits == 1;
}

/* Confirm the original private snapshot is still present, not re-created
 * from file handles or from the overwritten startup scratch. */
static int stable(const mp_bootroute *r, const uint8_t *config) {
    uint8_t bytes[PAGE];
    const mp_cachemap_info *i = &r->cache.info;
    return r->cache.map && !r->files.owner &&
           mp_cachemap_read(r->cache.map, i->start, bytes, PAGE) &&
           !memcmp(bytes, reference, PAGE) &&
           mp_cachemap_read(r->cache.map, i->config_va, bytes, PAGE) &&
           !memcmp(bytes, config, PAGE) &&
           mp_cachemap_read(r->cache.map, i->image_va, bytes, 512) &&
           !memcmp(bytes, reference+2*PAGE+512, 512) &&
           mp_cachemap_read(r->cache.map, i->loader.header_va, bytes, PAGE) &&
           !memcmp(bytes, reference+HEADER, PAGE);
}

/* The original test builder locates __text at +256, section.size at +144
 * and LC_UUID.uuid at +224 in the second page of the final member. */
static int cache_entry(uint8_t *p, const uint8_t *entry, const uint8_t *uuid, enum mode m) {
    uint8_t *code = p + RESTART;
    if (word(p+HEADER+216) != 0x1bu || word(p+HEADER+144) != MP_CACHEMAP_FIXTURE_RESTART)
        return 0;
    put(p+HEADER+144, sizeof cached, 8);
    memcpy(p+HEADER+224, uuid, 16);
    memcpy(code, entry, sizeof cached);
    if (word(code+sizeof cached-4) != 0xd61f0220u ||
        word(code+sizeof cached-20) != 0xf94007e0u) return 0;
    switch (m) {
    case READ_DISK:      put(code, 0xf9400025, 4); break; /* LDR X5,[X1] */
    case READ_OLD_STACK: put(code, 0xf85f83e5, 4); break; /* LDUR X5,[SP,#-8] */
    case WRITE_STACK:    put(code, 0xf90003ff, 4); break; /* STR XZR,[SP] */
    case RETURN_DISK:    put(code, 0xd61f0020, 4); break; /* BR X1 */
    case CACHE_SVC:      put(code, 0xd4001001, 4); break;
    case CACHE_UNDEFINED: put(code, 0, 4); break;
    case APP_LINK:       put(code+sizeof cached-4,  0xd63f0220, 4); break;
    case APP_ARG:        put(code+sizeof cached-20, 0xd2800000, 4); break;
    default: break;
    }
    return 1;
}

static int capture(void *ctx, mp_cpu *cpu, const uint8_t *p, size_t n) {
    ++*(size_t *)ctx;
    (void)cpu;
    for (size_t i=0; i<n; ++i) printf("%02x", (unsigned)p[i]);
    putchar('\n');
    return 0;
}

/* The interpreter predicts the exact block count per guest, not just a
 * total. The replay reports a case only after comparing its final state. */
static void coverage(FILE *out, unsigned layout, enum mode app, size_t count) {
    if (!count || fprintf(out, "bootrestart: layout %u app %d: %zu arithmetic blocks\n",
                          layout, (int)app, count) < 0) exit(1);
}

static mp_cpu run(file app, file view, file loader, file trusted, uint64_t slide, uint64_t cache_slide,
                  enum mode m, size_t budget, mp_cpu_backend backend, void *ctx, FILE *first_stops) {
    const char *args[] = {"mp-probe", "7", NULL};
    const char *env[] = {"MACPAD_PROBE=1", NULL};
    const char *apple[] = {"executable_path=/mp-probe", NULL};
    uint8_t stack[4*PAGE], expected[PAGE];
    mp_startup_t startup;
    mp_image a = {0}, l = {0};
    mp_ipc_t bus = {0};
    mp_bootroute r = {0};
    unsigned n = 0, restarts = 0, transfers = 0, services = 0;
#define CHECK(test) do { if (!(test)) { \
    char report[MP_BOOTSTOP_LINE_BYTES]; \
    fprintf(stderr, "bootrestart: mode %d line %d, services %u+%u: %s\n", \
            (int)m, __LINE__, n, services, #test); \
    if (mp_bootstop_format(&r, report, sizeof report)) fprintf(stderr, "%s\n", report); \
    exit(1); } } while (0)
    const int keep = m == VIEW || m >= STOP_VIEW;
    const mp_cachemap *snapshot = NULL;
    CHECK(!keep || (view_variant(app, m) && view_variant(view, m)));
    CHECK(variant(loader, slide, m) && variant(trusted, slide, m));
    CHECK(mp_image_open(&a, app.data, app.size, 0) &&
          mp_image_open_bootstrap(&l, loader.data, loader.size, slide));
    mp_image_seal(&a);
    CHECK(mp_startup_build(stack, sizeof stack, STACK, a.base, args, env, apple, &startup));
    mp_cachemeta_file members[FILES], refs[FILES];
    mp_cachemap_fixture(input, members);
    mp_cachemap_fixture(reference, refs);
    mp_image authorized = {0};
    CHECK(mp_image_open_bootstrap(&authorized, trusted.data, trusted.size, slide));
    mp_cachemap_pin pin = mp_cachemap_fixture_pin(refs, cache_slide);
    memcpy(pin.bootstrap.image_uuid, authorized.uuid, 16);
    mp_image_close(&authorized);
    if (m == UUID_LO || m == UUID_HI || m == WRONG_ID)
        pin.bootstrap.image_uuid[m == UUID_LO ? 0 : 15] ^= 1;
    CHECK(cache_entry(input, cached, pin.bootstrap.image_uuid, m) &&
          cache_entry(reference, pinned, pin.bootstrap.image_uuid, m));
    if (m == STALE_CACHE) input[RESTART] ^= 1;
    mp_cachemap_fixture_config(input, NULL);
    mp_cachemap_fixture_config(reference, expected);
    pin.config_reference = (mp_cachemeta_file){expected, PAGE};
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
        .file_directory=DIR, .files=files, .file_count=FILES, .cache_pin=&pin,
        .restart_reference={trusted.data, trusted.size}
    };
    mp_bootroute_config bad = c;
    bad.restart_reference.bytes = loader.data;
    CHECK(!mp_bootroute_open(&r, &bad));
    bad = c;
    --bad.restart_reference.size;
    CHECK(!mp_bootroute_open(&r, &bad));
    bad = c;
    bad.cache_pin = NULL;
    CHECK(!mp_bootroute_open(&r, &bad));
    const size_t text = (size_t)(l.text_addr - l.base);
    trusted.data[text] ^= 1;
    CHECK(!mp_bootroute_open(&r, &c));
    trusted.data[text] ^= 1;
    if (keep) {
        c.view_reference = (mp_cachemeta_file){view.data, view.size};
        bad = c;
        bad.restart_reference = (mp_cachemeta_file){0};
        CHECK(!mp_bootroute_open(&r, &bad));
        bad = c;
        bad.view_reference.bytes = app.data;
        CHECK(!mp_bootroute_open(&r, &bad));
        bad = c;
        --bad.view_reference.size;
        CHECK(!mp_bootroute_open(&r, &bad));
        view.data[a.entry-a.base] ^= 1;
        CHECK(!mp_bootroute_open(&r, &c));
        view.data[a.entry-a.base] ^= 1;
    }
    if (m == NO_REFERENCE) c.restart_reference = (mp_cachemeta_file){0};
    CHECK(mp_bootroute_open(&r, &c) && !r.cache.map);
    const uint32_t port_name = cache_slide ? 0xa0010907u : 0x703u;
    if (m == PORTS || m == EVENTS) CHECK(mp_guestports_open(&r.endpoints, &r.ports, port_name));
    if (m == EVENTS) CHECK(mp_guestports_enable_events(&r.endpoints, cache_slide ? 99 : 37));
    const uint64_t seq[] = {
        MP_CLOCKPAGE_ABSTIME, 179, MP_GUESTINIT_TASK_SELF, MP_GUESTINIT_REPLY_PORT,
        294, 74, 5, 463, 153, 463, 153, 463, 153, 536, 6, 6, 6, 6, 294
    };
    for (unsigned steps = 0; !r.stopped && steps < 8192; ++steps) {
        const mp_bootroute_event *e = mp_bootroute_next(&r, budget, backend, ctx);
        CHECK(e);
        if (e->reason == MP_ROUTE_LIMIT) continue;
        if (e->reason == MP_ROUTE_CACHE_RESTART) {
            CHECK(n == 19 && !restarts && !transfers && !r.entered && l.sealed &&
                  !r.files.owner && r.cache.map && r.cache.phase == MP_CACHE_RESTARTED &&
                  r.cache.word == 0xd61f0060u && !r.cache.link &&
                  r.cpu.sp == startup.sp && r.cpu.x[0] == startup.sp &&
                  r.cpu.x[1] == l.base && r.cpu.x[2] == pin.start &&
                  r.cpu.x[3] == r.cpu.pc && r.cpu.pc == e->pc &&
                  e->pc == r.cache.info.loader.entry_va &&
                  r.cpu.x[4] == c.absolute + c.sleep &&
                  r.cache.info.config_va == pin.start + 6 * PAGE);
            if (keep) {
                CHECK(stable(&r, expected));
                snapshot = r.cache.map;
            }
            ++restarts;
            if (m == INTERRUPT) break;
            continue;
        }
        if (e->reason == MP_ROUTE_HANDOFF) {
            CHECK(n == 19 && restarts == 1 && !transfers && !e->app && r.entered &&
                  (keep ? r.cache.map == snapshot && stable(&r, expected) : !r.cache.map) &&
                  !r.files.owner && l.sealed &&
                  e->pc == a.entry && r.cpu.pc == a.entry && r.cpu.sp == startup.sp &&
                  r.cpu.x[0] == 2 && r.cpu.x[1] == startup.sp + 16 &&
                  r.cpu.x[2] == startup.sp + 40 && r.cpu.x[3] == startup.sp + 56 &&
                  r.cpu.x[30] == 0 && r.cache.word == 0xd61f0220u);
            ++transfers;
            continue;
        }
        if (e->reason != MP_ROUTE_RESUME && e->reason != MP_ROUTE_EXITED) break;
        CHECK(e->trap.pc == e->pc && e->selector == e->trap.raw_x16 &&
              r.cpu.pc == e->trap.resume_pc && e->pc + 4 == r.cpu.pc);
        if (e->app) {
            CHECK(transfers == 1 && n == 19);
            if (keep) {
                static const unsigned calls[] = {294, 294, 294, 4, 1};
                CHECK(services < 5 && e->selector == calls[services]);
                if (services < 4) CHECK(r.cache.map == snapshot && stable(&r, expected));
                if (services < 3) {
                    CHECK(r.cpu.x[0] == (services == 1 ? 14u : 0u) &&
                          !!(r.cpu.nzcv & 0x20000000u) == (services == 1) && !r.cpu.x[1]);
                    if (services != 1) {
                        CHECK(r.cpu.sp == c.sp-16);
                        uint8_t base[8];
                        put(base, pin.start, 8);
                        CHECK(!memcmp(stack+(r.cpu.sp-STACK)+(services == 2 ? 8 : 0), base, 8));
                    }
                }
                if (services == 3) CHECK(r.cpu.x[0] == pin.name_size);
                if (services == 4) CHECK(!r.cache.map && r.cpu.sp == c.sp);
            } else CHECK(!r.cache.map);
            ++services;
            if (m == STOP_VIEW && services == 2) break;
            continue;
        }
        CHECK(n < sizeof seq / sizeof *seq && e->selector == seq[n]);
        ++n;
        if (n == 5) CHECK(r.cache_miss && r.cpu.x[0] == 12 && (r.cpu.nzcv & 0x20000000u));
        if (n == 6) CHECK(l.sealed && r.protection.seal_pc == e->pc && !r.cpu.x[0]);
        if (n == 9 || n == 11 || n == 13) CHECK(r.cpu.x[0] == PAGE && !r.cache.map);
        if (n == 14) CHECK(!r.cpu.x[0] && r.cache.map && !r.services.region_empty && l.sealed);
        if (n == 19) CHECK(!r.cpu.x[0] && !r.files.owner && r.cache.phase == MP_CACHE_READY);
    }
    if (m == INTERRUPT || m == STOP_VIEW)
        CHECK(!r.stopped && n == 19 && r.cache.map && !r.files.owner);
    else CHECK(r.stopped && !r.cache.map && !r.files.owner);
    if (m == VIEW) {
        CHECK(r.event.reason == MP_ROUTE_EXITED && r.process.exited && services == 5 &&
              r.process.status == 42 && !r.process.err.size &&
              r.process.out.size == pin.name_size &&
              !memcmp(r.process.out.bytes, pin.name, pin.name_size));
    } else if (m >= NO_VIEW) {
        CHECK(r.entered && transfers == 1 && restarts == 1 && n == 19 &&
              !r.process.out.size && !r.process.exited && l.sealed);
        if (m == STOP_VIEW) CHECK(services == 2 && stable(&r, expected));
        else if (m == NO_VIEW || m == REMAP)
            CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE &&
                  services == (m == NO_VIEW ? 0u : 1u) &&
                  r.event.selector == (m == NO_VIEW ? 294u : 536u));
        else {
            CHECK(services == 1 && r.event.reason == MP_ROUTE_FAULT);
            if (m == REENTER)
                CHECK(r.event.denied == MP_ROUTE_FETCH && r.event.address == r.cache.info.loader.entry_va);
            else if (m == GAP)
                CHECK(r.event.denied == MP_ROUTE_READ && r.event.address == pin.start+PAGE);
            else
                CHECK(r.event.denied == MP_ROUTE_WRITE && r.event.address ==
                      (m == WRITE_CONFIG ? r.cache.info.config_va : pin.start+8*PAGE));
        }
    } else if (m <= EVENTS) {
        CHECK(r.event.reason == MP_ROUTE_EXITED && transfers == 1 && r.process.exited &&
              services == (m == EVENTS ? 59u : m == PORTS ? 39u : 2u) &&
              r.process.status == 42 && !r.process.err.size && r.process.out.size == 1 &&
              r.process.out.bytes[0] == (m == GOOD ? '7' : (uint8_t)('7' + port_name + 4)));
        if (m != GOOD) CHECK(r.endpoints.count == 4 && !r.endpoints.events.active &&
                            !r.endpoints.member_of[0] &&
                            r.endpoints.member_of[3] == r.endpoints.names[1].name);
    } else {
        CHECK(!r.entered && !transfers && !services && !r.process.out.size &&
              l.sealed == (m != NO_REFERENCE));
        CHECK(restarts == (m == INTERRUPT || m >= READ_DISK));
        if (m != NO_REFERENCE && m != STALE_CACHE) CHECK(n == 19);
        switch (m) {
        case NO_REFERENCE: case STALE_CACHE:
            CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE &&
                  n == (m == NO_REFERENCE ? 5u : 13u) &&
                  r.event.selector == (m == NO_REFERENCE ? 74u : 536u));
            break;
        case UUID_LO: case UUID_HI:
            CHECK(r.event.reason == MP_ROUTE_RETURN && r.cpu.x[0] == 64);
            break;
        case WRONG_ID: case WRONG_SP: case WRONG_ARG: case WRONG_DISK: case WRONG_BASE:
        case WRONG_PC: case WRONG_TIME: case LINK: case RETURN_DISK:
            CHECK(r.event.reason == MP_ROUTE_FAULT && r.event.denied == MP_ROUTE_FETCH);
            break;
        case READ_DISK: case READ_OLD_STACK: case WRITE_STACK:
            CHECK(r.event.reason == MP_ROUTE_FAULT &&
                  r.event.denied == (m == WRITE_STACK ? MP_ROUTE_WRITE : MP_ROUTE_READ) &&
                  r.event.size == 8 && r.event.address ==
                    (m == READ_DISK ? l.base : m == READ_OLD_STACK ? c.sp-8 : c.sp));
            break;
        case CACHE_SVC: CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE); break;
        case CACHE_UNDEFINED: CHECK(r.event.reason == MP_ROUTE_UNSUPPORTED_INSN); break;
        case APP_LINK: case APP_ARG: CHECK(r.event.reason == MP_ROUTE_BAD_HANDOFF); break;
        case INTERRUPT: break;
        default: CHECK(0);
        }
    }
    /* Only a real terminal event can create a first-stop report. Exercise
     * it after the router has dropped its map; no guest read is possible. */
    {
        char report[MP_BOOTSTOP_LINE_BYTES] = "untouched";
        const size_t len = mp_bootstop_format(&r, report, sizeof report);
        if (!r.stopped || r.event.reason == MP_ROUTE_EXITED) {
            CHECK(!len && !strcmp(report, "untouched"));
        } else {
            static const char *const reason[] = {
                [NO_REFERENCE] = "unsupported-service",
                [STALE_CACHE] = "unsupported-service",
                [UUID_LO] = "unexpected-return", [UUID_HI] = "unexpected-return",
                [WRONG_ID] = "fault", [WRONG_SP] = "fault", [WRONG_ARG] = "fault",
                [WRONG_DISK] = "fault", [WRONG_BASE] = "fault", [WRONG_PC] = "fault",
                [WRONG_TIME] = "fault", [LINK] = "fault",
                [READ_DISK] = "fault", [READ_OLD_STACK] = "fault", [WRITE_STACK] = "fault",
                [RETURN_DISK] = "fault", [CACHE_SVC] = "unsupported-service",
                [CACHE_UNDEFINED] = "unsupported-insn",
                [APP_LINK] = "rejected-handoff", [APP_ARG] = "rejected-handoff",
                [NO_VIEW] = "unsupported-service", [WRITE_CONFIG] = "fault",
                [WRITE_RW] = "fault", [GAP] = "fault", [REENTER] = "fault",
                [REMAP] = "unsupported-service"
            };
            char prefix[MP_BOOTSTOP_LINE_BYTES];
            const char *phase = transfers ? "app" : restarts ? "cached-loader" : "standalone-loader";
            CHECK(reason[m]);
            int p = snprintf(prefix, sizeof prefix, "first-stop/v1 phase=%s reason=%s ", phase, reason[m]);
            CHECK(p > 0 && (size_t)p < sizeof prefix && len > (size_t)p &&
                  strlen(report) == len && !memcmp(report, prefix, (size_t)p));
            /* Cached entry's text is exactly 256 bytes from its header.
             * Denied read/write operands deliberately differ from the PC. */
            if (m == READ_DISK || m == READ_OLD_STACK || m == WRITE_STACK || m == CACHE_UNDEFINED)
                CHECK(strstr(report, " pc=cache+0x100 "));
            if (m == CACHE_SVC) CHECK(strstr(report, " trap=cache+0x100 "));
            if (m == NO_REFERENCE) CHECK(strstr(report, " svc=bsd:74"));
            if (m == STALE_CACHE || m == REMAP) CHECK(strstr(report, " svc=bsd:536"));
            if (m == RETURN_DISK || m == REENTER)
                CHECK(strstr(report, " target=outside access=fetch "));
            if (m == APP_LINK || m == APP_ARG)
                CHECK(strstr(report, " target=app+0x") && strstr(report, " access=fetch "));
            char second[MP_BOOTSTOP_LINE_BYTES] = "unchanged";
            CHECK(!mp_bootstop_format(&r, second, len) && !strcmp(second, "unchanged"));
            CHECK(mp_bootroute_next(&r, 17, NULL, NULL) == &r.event &&
                  mp_bootstop_format(&r, second, len+1) == len && !strcmp(report, second));
            if (first_stops)
                CHECK(fprintf(first_stops, "synthetic bootrestart layout=%u mode=%d: %s\n",
                              (unsigned)!!cache_slide, (int)m, report) >= 0);
        }
    }
    if (keep) CHECK(!memcmp(app.data, view.data, app.size));
    CHECK(!memcmp(loader.data, trusted.data, loader.size));
    if (m != STALE_CACHE) CHECK(!memcmp(input, reference, BYTES));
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
    const int show_stops = argc == 12 && !strcmp(argv[1], "--first-stops");
    if (show_stops) { ++argv; --argc; }
    const int emit = (argc == 12 || argc == 13) && !strcmp(argv[1], "--capture");
    FILE *expected = NULL;
    if (emit) {
        if (argc == 13) {
            expected = fopen(argv[2], "wx");
            if (!expected) return 1;
            ++argv;
        }
        ++argv;
    } else if (argc != 11) return 2;
    for (unsigned i=0; i<2; ++i) {
        uint64_t slide = i ? UINT64_C(0x310000000) : UINT64_C(0x300000000);
        for (enum mode m=GOOD; m<MODES; ++m) {
            if (emit && m > VIEW) break;
            const int inspect = m == VIEW || m >= NO_VIEW;
            file view = inspect ? load(argv[10]) : (file){0};
            file app = load(argv[inspect ? 9 : m == EVENTS ? 4 : m == PORTS ? 3 : 1+i]);
            file loader = load(argv[5+i]), trusted = load(argv[7+i]);
            if (emit) {
                size_t count = 0;
                run(app, view, loader, trusted, slide, i*PAGE, m, 2048, capture, &count, NULL);
                if (expected) coverage(expected, i, m, count);
            } else {
                mp_cpu a = run(app, view, loader, trusted, slide, i*PAGE, m, 1, NULL, NULL,
                               show_stops ? stdout : NULL);
                if (m <= VIEW) {
#ifdef MP_BOOTCACHE_REPLAY
                    mp_replay_stats stats = {0};
                    mp_cpu b = run(app, view, loader, trusted, slide, i*PAGE, m, 2048, mp_replay_backend, &stats, NULL);
                    if (stats.declined) {
                        fputs("bootrestart: missing translated block\n", stderr);
                        return 1;
                    }
#else
                    mp_cpu b = run(app, view, loader, trusted, slide, i*PAGE, m, 71, NULL, NULL, NULL);
#endif
                    if (a.pc != b.pc || a.sp != b.sp || a.nzcv != b.nzcv ||
                        memcmp(a.x, b.x, sizeof a.x)) return 1;
#ifdef MP_BOOTCACHE_REPLAY
                    coverage(stdout, i, m, stats.accepted);
#endif
                }
            }
            free(view.data);
            free(app.data);
            free(loader.data);
            free(trusted.data);
        }
    }
    if (expected && fclose(expected)) return 1;
    if (!emit) printf("bootrestart: synthetic fixture only: seal -> 536 -> 294 -> UUID -> BR X3 -> cached LC_MAIN -> "
                      "stream/ports/events/view -> exit 42; 16 positives and %d controls\n", 2*(MODES-4));
    return ferror(stdout) || fflush(stdout) ? 1 : 0;
}
