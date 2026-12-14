#include "mp_cacherequest.h"
#include "../cachemap/test_fixture.h"
#ifdef MP_REQUEST_REPLAY
#include "../jitreplay/mp_replay.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "cacherequest:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define STACK UINT64_C(0x700000000)
#define CODE UINT64_C(0x100000000)
#define DIR "/Examples/Caches"
#define MAIN DIR "/Cache64a"
enum { OWNER = 73, PAGE = 16384, SIZE = 1024 + 2 * PAGE,
       FILES = MP_CACHEMAP_FIXTURE_FILES, BYTES = MP_CACHEMAP_FIXTURE_BYTES,
       TEXT = 0x1fc, NAMES = 0x200, FDS = 16, ROWS = 64, FD_BYTES = 3 * 12, ROW_BYTES = 7 * 48 };
static const uint8_t code[] = {
#include "probe.inc"
};
static uint8_t input[BYTES], reference[BYTES];

typedef struct {
    uint8_t stack[SIZE];
    mp_cachemap *map;
    unsigned copyins, deny, reads, writes, entered;
} guest;

static int within(uint64_t a, size_t n) {
    return n && a >= STACK && a - STACK < SIZE && n <= SIZE - (a - STACK);
}

static int fetch(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    guest *g = ctx;
    if (n != 4 || (a & 3)) return 0;
    if (a >= CODE && a - CODE < TEXT) {
        memcpy(p, code + (a - CODE), n);
        return 1;
    }
    if (!mp_cachemap_fetch(g->map, a, p, n)) return 0;
    ++g->entered;
    return 1;
}

static int read_data(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    guest *g = ctx;
    if (within(a, n)) memcpy(p, g->stack + (a - STACK), n);
    else if (a >= CODE + NAMES && a - CODE < sizeof code && n <= sizeof code - (a - CODE))
        memcpy(p, code + (a - CODE), n);
    else {
        if (!mp_cachemap_read(g->map, a, p, n)) return 0;
        ++g->reads;
    }
    return 1;
}

static int store(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    guest *g = ctx;
    if (within(a, n)) memcpy(g->stack + (a - STACK), p, n);
    else {
        if (!mp_cachemap_write(g->map, a, p, n)) return 0;
        ++g->writes;
    }
    return 1;
}

static int copyout(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    return within(a, n) && store(ctx, a, p, n);
}

static int copyin(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    guest *g = ctx;
    ++g->copyins;
    if (g->copyins == g->deny || !within(a, n)) return 0;
    memcpy(p, g->stack + (a - STACK), n);
    return 1;
}

/* Replay only the guest SVC with a fresh CPU and copy of the request.
 * Every invalid variant must leave the empty reservation and FDs live. */
static void reject(guest *g, const mp_cachemap_pin *pin, mp_darwinfiles *table,
                   mp_bootsvc_t *svc, mp_cpu cpu, uint32_t owner, unsigned copies) {
    cpu.pc -= 4;
    const mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, 1, fetch, read_data, store, g);
    CHECK(stop == MP_CPU_SVC && !g->map);
    mp_darwin_trap trap = {.pc=93};
    mp_cpu before;
    memcpy(&before, &cpu, sizeof before);
    g->copyins = 0;
    const mp_darwin_result result =
        mp_cacherequest_handle(&g->map, pin, svc, table, owner, &cpu, stop,
                               fetch, copyin, g, &trap);
    CHECK(!g->map && g->copyins == copies);
    if (result == MP_DARWIN_RESUME) {
        CHECK((cpu.x[0] == 9 || cpu.x[0] == 14) && !cpu.x[1] && (cpu.nzcv & 0x20000000));
    } else {
        CHECK(result == (owner == OWNER ? MP_DARWIN_UNSUPPORTED : MP_DARWIN_INVALID));
        CHECK(!memcmp(&before, &cpu, sizeof before));
    }
    CHECK(trap.pc == (owner == OWNER ? cpu.pc - 4 : 93));
}

static void controls(guest *g, const mp_cachemap_pin *pin, mp_darwinfiles *table,
                     mp_bootsvc_t *svc, mp_cpu cpu) {
    mp_darwinfiles saved;
    memcpy(&saved, table, sizeof saved);
    CHECK(cpu.x[0] == FILES && cpu.x[1] == STACK + FDS &&
          cpu.x[2] == 7 && cpu.x[3] == STACK + ROWS);
    for (unsigned i = 0; i < FD_BYTES + ROW_BYTES; ++i) {
        uint8_t *b = g->stack + (i < FD_BYTES ? FDS + i : ROWS + i - FD_BYTES);
        for (unsigned bit = 0; bit < 8; ++bit) {
            *b ^= (uint8_t)(1u << bit);
            reject(g, pin, table, svc, cpu, OWNER, 2);
            *b ^= (uint8_t)(1u << bit);
        }
    }
    const struct { unsigned reg; uint64_t value; } invalid[] = {
        {0, 0}, {0, 4}, {0, UINT64_C(0x100000003)}, {1, 0}, {1, STACK+1}, {1, STACK+ROWS-8},
        {1, pin->start-4}, {1, UINT64_MAX-3}, {2, 2}, {2, 49}, {2, UINT64_C(0x100000007)},
        {3, STACK+4}, {3, STACK+FDS}, {3, pin->start}, {3, UINT64_MAX-7},
        {16, 294}, {16, UINT64_C(0x100000218)}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        mp_cpu c = cpu;
        c.x[invalid[i].reg] = invalid[i].value;
        reject(g, pin, table, svc, c, OWNER, 0);
    }
    reject(g, pin, table, svc, cpu, OWNER + 1, 0);
    CHECK(mp_bootsvc_set_empty_region(svc, 0));
    reject(g, pin, table, svc, cpu, OWNER, 0);
    CHECK(!svc->region_empty && mp_bootsvc_set_empty_region(svc, 1));
    mp_cachemap_pin past = *pin;
    past.bootstrap.slide = 2 * PAGE;
    past.start = past.bootstrap.region_base + past.bootstrap.slide;
    reject(g, &past, table, svc, cpu, OWNER, 2); /* exclusive on this syscall */
    const uint64_t bad_fds[] = {0, 1, 2, 3, 7, UINT64_C(0x100000004), UINT64_MAX};
    mp_guestfs_file_t file = {.owner = OWNER + 1};
    for (size_t i = 0; i < sizeof bad_fds / sizeof *bad_fds; ++i)
        CHECK(!mp_darwinfiles_view(table, OWNER, bad_fds[i], &file) && file.owner == OWNER + 1);
    CHECK(!mp_darwinfiles_view(table, OWNER + 1, 4, &file) && file.owner == OWNER + 1);
    CHECK(mp_darwinfiles_view(table, OWNER, 4, &file) && file.owner == OWNER && file.length == PAGE);
    g->deny = 1;
    reject(g, pin, table, svc, cpu, OWNER, 1);
    g->deny = 2;
    reject(g, pin, table, svc, cpu, OWNER, 2);
    g->deny = 0;
    g->copyins = 0;
    CHECK(svc->region_empty == 1 && !memcmp(&saved, table, sizeof saved));
}

enum mode { VALID, MISSING, BAD_UUID, SHORT, STALE_TEXT, STALE_PADDING, ALIAS, DENY };
static mp_cpu run(enum mode mode, uint64_t slide, mp_cpu_backend backend, void *backend_ctx,
                  int mutate) {
    mp_cachemeta_file members[FILES], refs[FILES];
    mp_cachemap_fixture(input, members);
    mp_cachemap_fixture(reference, refs);
    mp_cachemap_pin pin = mp_cachemap_fixture_pin(mode == ALIAS ? members : refs, slide);
    mp_guestfs_file_t files[] = {
        {OWNER, MAIN, members[0].bytes, members[0].size},
        {OWNER, MAIN ".01", members[1].bytes, members[1].size},
        {OWNER, MAIN ".02", members[2].bytes, members[2].size}
    };
    if (mode == BAD_UUID) input[3 * PAGE + 103] ^= 1;
    if (mode == SHORT) files[2].length = PAGE - 1;
    if (mode == STALE_TEXT) input[4 * PAGE + 256] ^= 1;
    if (mode == STALE_PADDING) input[BYTES - 1] ^= 1;
    mp_darwinfiles table;
    CHECK(mp_darwinfiles_init(&table, OWNER, DIR, files, mode == MISSING ? FILES - 1 : FILES));
    mp_bootsvc_t svc;
    CHECK(mp_bootsvc_init(&svc) && mp_bootsvc_set_empty_region(&svc, 1));
    mp_cpu cpu = {.pc=CODE, .sp=STACK+SIZE};
    guest g = {.deny=mode == DENY ? 2u : 0u};
    const unsigned selectors[] = {294, 5, 463, 153, 463, 153, 463, 153, 536, 6, 6, 6, 6, 294};
    size_t n = 0;
    mp_cpu_stop stop = MP_CPU_LIMIT;
    for (unsigned step = 0; step < 1024; ++step) {
        stop = mp_cpu_run_mapped_with_backend(&cpu, backend ? 1024 : 1, fetch, read_data,
                                              store, &g, backend, backend_ctx);
        if (stop == MP_CPU_EXIT) break;
        if (stop == MP_CPU_LIMIT) { CHECK(!backend); continue; }
        if (stop != MP_CPU_SVC)
            fprintf(stderr, "request: mode %d, stop %u, pc %#llx, traps %zu\n", (int)mode,
                    (unsigned)stop, (unsigned long long)cpu.pc, n);
        CHECK(stop == MP_CPU_SVC && n < sizeof selectors / sizeof *selectors &&
              cpu.x[16] == selectors[n]);
        const unsigned sel = selectors[n++];
        mp_darwin_trap trap;
        mp_darwin_result result;
        if (sel == 536) {
            CHECK(!g.map && svc.region_empty == 1 && !g.entered && !g.writes && !g.reads);
            if (mutate) controls(&g, &pin, &table, &svc, cpu);
            result = mp_cacherequest_handle(&g.map, &pin, &svc, &table, OWNER, &cpu,
                                            stop, fetch, copyin, &g, &trap);
            CHECK(g.copyins == 2 && trap.pc + 4 == cpu.pc && trap.raw_x16 == 536);
            if (mode == STALE_TEXT || mode == STALE_PADDING || mode == ALIAS) {
                CHECK(result == MP_DARWIN_UNSUPPORTED && !g.map && svc.region_empty == 1);
                break;
            }
            if (mode == DENY) CHECK(!g.map && svc.region_empty == 1 && cpu.x[0] == 14);
            else CHECK(g.map && !svc.region_empty && !cpu.x[0] && !(cpu.nzcv & 0x20000000));
        } else if (sel == 294 && !g.map) {
            result = mp_bootsvc_handle(&svc, &cpu, stop, fetch, copyout, &g, &trap);
            CHECK(n == 1 && cpu.x[0] == 12 && (cpu.nzcv & 0x20000000));
        } else if (sel == 294) {
            CHECK(n == 14 && !svc.region_empty);
            for (size_t j = 0; j < MP_GUESTFS_MAX_HANDLES; ++j) CHECK(!table.fs.handles[j].id);
            mp_guestfs_file_t closed = {0};
            for (uint64_t fd = 3; fd <= 6; ++fd) CHECK(!mp_darwinfiles_view(&table, OWNER, fd, &closed));
            mp_darwinfiles_clear(&table);
            /* No live descriptor, no aliased member storage: this task owns its map. */
            memset(input, 0xa7, sizeof input);
            result = mp_cachemap_query(g.map, &cpu, stop, fetch, copyout, &g, &trap);
            CHECK(!cpu.x[0] && !(cpu.nzcv & 0x20000000));
        } else {
            result = mp_darwinfiles_handle(&table, &cpu, stop, fetch, read_data, copyout, &g, &trap);
        }
        CHECK(result == MP_DARWIN_RESUME && trap.raw_x16 == sel && trap.pc + 4 == cpu.pc);
    }
    if (mode == VALID) {
        mp_cachemap_info info;
        CHECK(mp_cachemap_describe(g.map, &info));
        CHECK(n == 14 && stop == MP_CPU_EXIT && cpu.sp == STACK + SIZE && cpu.x[0] == 42 &&
              cpu.x[9] == info.start && cpu.x[11] == slide && cpu.x[12] == info.loader.entry_va &&
              cpu.x[13] == info.image_va && cpu.pc == info.loader.entry_va + 14 * 4 &&
              g.entered >= 15 && g.writes == 1 && g.reads == 7);
        uint8_t actual[8], expected[8] = {42};
        CHECK(mp_cachemap_read(g.map, info.start + 8 * PAGE, actual, sizeof actual) &&
              !memcmp(actual, expected, sizeof actual));
    } else {
        CHECK(!g.map && !g.entered && !g.writes && !g.reads && svc.region_empty == 1);
        if (mode == STALE_TEXT || mode == STALE_PADDING || mode == ALIAS)
            CHECK(n == 9 && stop == MP_CPU_SVC);
        else CHECK(stop == MP_CPU_EXIT && cpu.x[0] == 64 && cpu.sp == STACK + SIZE &&
                   n == (mode == MISSING ? 7u : mode == DENY ? 9u : 8u));
    }
    mp_cachemap_close(&g.map);
    mp_darwinfiles_clear(&table);
    return cpu;
}

static int capture(void *ctx, mp_cpu *cpu, const uint8_t *code_bytes, size_t n) {
    (void)ctx;
    (void)cpu;
    for (size_t i = 0; i < n; ++i) printf("%02x", (unsigned)code_bytes[i]);
    putchar('\n');
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--emit"))
        return fwrite(code, 1, sizeof code, stdout) == sizeof code ? 0 : 1;
    if (argc == 2 && !strcmp(argv[1], "--capture")) {
        run(VALID, PAGE, capture, NULL, 0);
        return 0;
    }
    if (argc != 1) return 2;
    for (unsigned i = 0; i < 2; ++i) {
        mp_cpu first = run(VALID, i * PAGE, NULL, NULL, i == 0);
#ifdef MP_REQUEST_REPLAY
        mp_replay_stats stats = {0};
        mp_cpu second = run(VALID, i * PAGE, mp_replay_backend, &stats, 0);
        CHECK(stats.accepted && !stats.declined);
        printf("cacherequest: slide %u, %zu emitted arithmetic blocks, zero misses\n",
               i * PAGE, stats.accepted);
#else
        mp_cpu second = run(VALID, i * PAGE, NULL, NULL, 0);
#endif
        CHECK(!memcmp(first.x, second.x, sizeof first.x) && first.sp == second.sp &&
              first.pc == second.pc && first.nzcv == second.nzcv);
        for (enum mode m = MISSING; m <= DENY; ++m) run(m, i * PAGE, NULL, NULL, 0);
    }
    puts("cacherequest: guest miss -> 3 reads -> 536 -> all closes -> 294 -> restart 42; "
         "2 slides, 2976 rejected wire bit flips, 14 failure paths");
    return 0;
}
