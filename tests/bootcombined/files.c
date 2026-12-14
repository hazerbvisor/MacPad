#include "../../bootroute/mp_bootroute.h"
#include "../../cachemeta/mp_cachemeta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = MP_DARWINFILES_PAGE };
#include "../../darwinfiles/test_pages.h"

enum test_case {
    SINGLE, BLOCK, ALTERNATE, MISSING, SHORT_PAGE, WRONG_UUID, NO_STACK,
    DISABLED, EARLY_OPEN, FROM_APP, CASES
};

/* Negative controls change a single selector in our guest *before* mapping.
 * A selector from the wrong stage must not reach the file table. */
static int redirect(uint8_t *p, size_t size, mp_image *m, unsigned selector) {
    uint32_t old = UINT32_C(0xd2800010) | (selector << 5); /* movz x16,#n */
    size_t off = (size_t)(m->text_addr - m->base);
    size_t length = (size_t)m->text_size;
    mp_image_close(m);
    if (off > size || length > size - off) return 0;
    unsigned count = 0;
    for (size_t i = off; i + 4 <= off + length; i += 4) {
        uint32_t word = 0;
        for (unsigned j = 0; j < 4; ++j) word |= (uint32_t)p[i+j] << (8*j);
        if (word != old) continue;
        put(p + i, UINT32_C(0xd28000b0), 4); /* movz x16,#5 */
        ++count;
    }
    return count == 1;
}

static void check(uint8_t *app, size_t na, uint8_t *loader, size_t nl,
                  uint64_t slide, enum test_case mode) {
    const char *args[] = {"mp-probe", "7", NULL};
    const char *env[] = {"MACPAD_PROBE=1", NULL};
    const char *apple[] = {"executable_path=/mp-probe", NULL};
    const uint64_t base = UINT64_C(0x700000000);
    uint8_t stack[4 * PAGE];
    const size_t stack_size = mode == NO_STACK ? 2 * PAGE : sizeof stack;
    mp_startup_t startup;
    mp_ipc_t bus = {0};
    mp_image a = {0}, l = {0};
    mp_bootroute r = {0};
    unsigned requests = 0, transfers = 0;
#define REQUIRE(expr) do { if (!(expr)) { \
    fprintf(stderr, "files mode=%u line=%d requests=%u reason=%u pc=%#llx X0=%#llx: %s\n", \
            (unsigned)mode, __LINE__, requests, (unsigned)r.event.reason, \
            (unsigned long long)r.event.pc, (unsigned long long)r.cpu.x[0], #expr); \
    exit(1); } } while (0)
    REQUIRE(mp_image_open(&a, app, na, 0) && mp_image_open_bootstrap(&l, loader, nl, slide));
    if (mode == EARLY_OPEN) {
        REQUIRE(redirect(loader, nl, &l, 294));
        REQUIRE(mp_image_open_bootstrap(&l, loader, nl, slide));
    }
    if (mode == FROM_APP) {
        REQUIRE(redirect(app, na, &a, 4));
        REQUIRE(mp_image_open(&a, app, na, 0));
    }
    mp_image_seal(&a);
    REQUIRE(mp_startup_build(stack, stack_size, base, a.base, args, env, apple, &startup));
    headers();
    mp_guestfs_file_t files[] = {{73, MEMBER, pages[0], PAGE}, {73, MEMBER ".01", pages[1], PAGE}};
    if (mode == ALTERNATE) {
        memcpy(pages[0] + 664, ".13.map", 8);
        files[1].path = MEMBER ".13.map";
    } else if (mode == WRONG_UUID) pages[1][103] ^= 1;
    else if (mode == SHORT_PAGE) --files[1].length;
    mp_bootroute_config c = {
        .app=&a, .loader=&l, .bus=&bus, .stack=stack, .stack_size=stack_size,
        .stack_base=base, .sp=startup.sp, .empty_base=REGION, .empty_size=2 * PAGE,
        .absolute=UINT64_C(0x1fffffff0), .sleep=64,
        .pid=73, .kernel=91, .self_name=0x103, .reply_name=0x203,
        .file_directory=DIR, .files=files, .file_count=mode == MISSING ? 1 : 2
    };
    mp_bootroute_config bad = c;
    bad.empty_base = bad.empty_size = 0;
    REQUIRE(!mp_bootroute_open(&r, &bad));
    bad = c;
    bad.file_directory = NULL;
    REQUIRE(!mp_bootroute_open(&r, &bad));
    ++files[0].owner;
    REQUIRE(!mp_bootroute_open(&r, &c) && !r.ports.bus && !r.files.owner);
    --files[0].owner;
    for (size_t i=0; i<MP_IPC_MAX_PORTS; ++i) REQUIRE(!bus.ports[i].id);
    if (mode == DISABLED) {
        c.file_directory = NULL;
        c.files = NULL;
        c.file_count = 0;
    }
    REQUIRE(mp_bootroute_open(&r, &c) && !r.cache_miss);
    const uint64_t expected[] = {
        MP_CLOCKPAGE_ABSTIME, 179, MP_GUESTINIT_TASK_SELF, MP_GUESTINIT_REPLY_PORT,
        294, 5, 463, 153, 6, 464, 414, 399, 6, 74, 4, 1
    };
    const unsigned results[] = {3, 4, PAGE, 0, 5, PAGE, 0, 0};
    for (unsigned i = 0; i < 2048 && !r.stopped; ++i) {
        const mp_bootroute_event *e = mp_bootroute_next(&r, mode == SINGLE ? 1 : 1024, NULL, NULL);
        REQUIRE(e);
        if (e->reason == MP_ROUTE_LIMIT) { REQUIRE(mode == SINGLE); continue; }
        if (e->reason == MP_ROUTE_HANDOFF) {
            REQUIRE(requests == 14 && !transfers && !e->app && r.entered &&
                    l.sealed && !r.files.owner && !r.config.files && !r.cache_miss &&
                    e->pc == a.entry && r.cpu.sp == startup.sp);
            ++transfers;
            continue;
        }
        if (e->reason != MP_ROUTE_RESUME && e->reason != MP_ROUTE_EXITED) break;
        REQUIRE(requests < sizeof expected / sizeof *expected &&
                e->selector == expected[requests] && e->selector == e->trap.raw_x16 &&
                e->pc == e->trap.pc && e->pc + 4 == r.cpu.pc && e->app == (requests >= 14));
        const unsigned n = requests++;
        if (n < 4) REQUIRE(!r.cache_miss);
        if (n == 4) REQUIRE(r.cpu.x[0] == 12 && (r.cpu.nzcv & 0x20000000u) &&
                            r.cache_miss == (mode != DISABLED) && !l.sealed);
        if (n >= 5 && n <= 12) {
            unsigned result = results[n - 5];
            int error = 0;
            if (mode == NO_STACK && n == 7) {
                result = 14;
                error = 1;
                REQUIRE(e->denied == MP_ROUTE_COPYOUT && e->address < base && e->size == PAGE);
            } else if (mode == MISSING && n == 9) {
                result = 2;
                error = 1;
            } else if (mode == SHORT_PAGE && n == 10) --result;
            REQUIRE(r.files.owner == c.pid && r.cache_miss && !l.sealed &&
                    r.cpu.x[0] == result && !r.cpu.x[1] &&
                    !!(r.cpu.nzcv & 0x20000000u) == error);
            if (n == 10) {
                const uint64_t x = r.cpu.x[21], y = r.cpu.x[22];
                REQUIRE(x >= base && x - base <= stack_size - 2 * PAGE && y == x + PAGE);
                const uint8_t *first = stack + (size_t)(x - base);
                REQUIRE(!memcmp(first, pages[0], PAGE) && !memcmp(first + PAGE, pages[1], result));
                if (mode != SHORT_PAGE) {
                    mp_cachemeta_target target = {{1}, MP_CACHEMETA_ARM64E, 2, 1};
                    target.uuid[15] = 0x81;
                    const mp_cachemeta_file copies[] = {{first, PAGE}, {first + PAGE, PAGE}};
                    mp_cachemeta_report report;
                    REQUIRE(mp_cachemeta_check(copies, 2, &target, &report) ==
                            (mode == WRONG_UUID ? MP_CACHEMETA_UUID : MP_CACHEMETA_OK));
                } else REQUIRE(!first[2 * PAGE - 1]);
            }
            if (n == 12)
                for (size_t j = 0; j < MP_GUESTFS_MAX_HANDLES; ++j)
                    REQUIRE(!r.files.fs.handles[j].id);
        }
        if (n == 13) REQUIRE(l.sealed && e->pc == r.protection.seal_pc);
    }
    REQUIRE(r.stopped && !r.files.owner && !r.files.fs.count && !r.cache_miss &&
            !r.config.files && !r.config.file_directory && !r.config.file_count);
    if (mode <= ALTERNATE) {
        REQUIRE(transfers == 1 && requests == 16 && r.event.reason == MP_ROUTE_EXITED &&
                r.process.out.size == 1 && r.process.out.bytes[0] == '7' &&
                r.process.exited && r.process.status == 42 && !r.process.err.size);
    } else if (mode == DISABLED || mode == EARLY_OPEN || mode == FROM_APP) {
        REQUIRE(r.event.reason == MP_ROUTE_UNSUPPORTED_SERVICE && r.event.selector == 5 &&
                r.event.trap.raw_x16 == 5 && transfers == (mode == FROM_APP) &&
                requests == (mode == DISABLED ? 5u : mode == EARLY_OPEN ? 4u : 14u));
    } else {
        REQUIRE(!transfers && !l.sealed && !r.entered && !r.protection.seal_pc &&
                !r.process.out.size && r.event.reason == MP_ROUTE_RETURN && r.cpu.x[0] == 64 &&
                r.cpu.sp == startup.sp && requests == (mode == NO_STACK ? 8u :
                    mode == MISSING ? 10u : mode == SHORT_PAGE ? 11u : 13u));
    }
    mp_bootroute_close(&r);
    for (size_t i = 0; i < MP_IPC_MAX_PORTS; ++i) REQUIRE(!bus.ports[i].id);
    mp_image_close(&l);
    mp_image_close(&a);
#undef REQUIRE
}

void mp_test_files(uint8_t *app, size_t na, uint8_t *loader, size_t nl, uint64_t slide) {
    for (enum test_case mode = SINGLE; mode < CASES; ++mode) {
        uint8_t *a = malloc(na), *l = malloc(nl);
        if (!a || !l) exit(1);
        memcpy(a, app, na);
        memcpy(l, loader, nl);
        check(a, na, l, nl, slide, mode);
        free(a);
        free(l);
    }
}
