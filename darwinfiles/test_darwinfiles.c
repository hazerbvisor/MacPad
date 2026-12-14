#include "mp_darwinfiles.h"
#include "../bootsvc/mp_bootsvc.h"
#include "../cachemeta/mp_cachemeta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

enum { PAGE = MP_DARWINFILES_PAGE, OWNER = 9, CODE = 0x10000, STACK = 0x50000,
       FIRST = STACK + 16, SECOND = FIRST + PAGE, TOP = SECOND + PAGE };
#define REGION UINT64_C(0x180000000)
#define DIR "/Examples/Caches"
#define MEMBER DIR "/Cache64e"
static const uint8_t code[] = {
#include "probe.inc"
};
static uint8_t pages[2][PAGE];
typedef struct {
    uint8_t stack[TOP - STACK];
    unsigned copies, stores;
    int deny_second;
} guest;

static int fetch(void *ctx, uint64_t pc, uint8_t *out, size_t n) {
    (void)ctx;
    if (n != 4 || (pc & 3) || pc < CODE || pc > CODE + 0x158 - n) return 0;
    memcpy(out, code + (pc - CODE), n);
    return 1;
}

static int read_data(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    guest *g = ctx;
    if (n && addr >= STACK && addr < TOP && n <= TOP - addr)
        memcpy(dst, g->stack + (addr - STACK), n);
    else if (n && addr >= CODE + 0x158 && addr < CODE + sizeof code &&
             n <= CODE + sizeof code - addr)
        memcpy(dst, code + (addr - CODE), n);
    else return 0;
    return 1;
}

static int store(void *ctx, uint64_t addr, uint8_t *src, size_t n) {
    guest *g = ctx;
    if (addr != STACK || n != 16) return 0;
    ++g->stores;
    memcpy(g->stack, src, n);
    return 1;
}

static int copyout(void *ctx, uint64_t addr, uint8_t *src, size_t n) {
    guest *g = ctx;
    ++g->copies;
    if (!n || addr < FIRST || addr >= TOP || n > TOP - addr ||
        (g->deny_second && (addr >= SECOND || n > SECOND - addr))) return 0;
    memcpy(g->stack + (addr - STACK), src, n);
    return 1;
}

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(value >> (i * 8));
}

static void headers(void) {
    memset(pages, 0, sizeof pages);
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t *p = pages[i];
        memcpy(p, "dyld_v1  arm64e", 16);
        put(p + 16, 552, 4);
        put(p + 20, 1, 4);
        p[88] = (uint8_t)(i + 1);
        p[103] = 0x81;
        put(p + 104, 2, 8);
        put(p + 216, 1, 4);
        put(p + 224, REGION, 8);
        put(p + 232, 2 * PAGE, 8);
        put(p + 456, 1, 4);
        put(p + 552, REGION + i * PAGE, 8);
        put(p + 560, PAGE, 8);
        put(p + 576, 1, 4);
        put(p + 580, 1, 4);
        for (unsigned j = 1024; j < PAGE; ++j) p[j] = (uint8_t)(i + 7 * j);
    }
    put(pages[0] + 392, 640, 4);
    put(pages[0] + 396, 1, 4);
    memcpy(pages[0] + 640, pages[1] + 88, 16);
    put(pages[0] + 656, PAGE, 8);
    memcpy(pages[0] + 664, ".01", 4);
}

enum mode { GOOD, MISSING, SHORT, WRONG_UUID, BLOCKED, DIFFERENT_SUFFIX, INVALID_SUFFIX };

static void run(enum mode mode) {
    headers();
    mp_guestfs_file_t files[] = {
        {OWNER, MEMBER, pages[0], PAGE}, {OWNER, MEMBER ".01", pages[1], PAGE}
    };
    if (mode == SHORT) --files[1].length;
    if (mode == WRONG_UUID) pages[1][103] ^= 1;
    if (mode == DIFFERENT_SUFFIX) {
        memcpy(pages[0] + 664, ".13.map", 8);
        files[1].path = MEMBER ".13.map";
    }
    if (mode == INVALID_SUFFIX) memset(pages[0] + 664, 'z', 8);
    guest g = {.deny_second = mode == BLOCKED};
    memset(g.stack, 0xa5, sizeof g.stack);
    mp_darwinfiles table;
    mp_bootsvc_t service;
    CHECK(mp_darwinfiles_init(&table, OWNER, DIR, files, mode == MISSING ? 1 : 2));
    CHECK(mp_bootsvc_init(&service) && mp_bootsvc_set_empty_region(&service, 1));
    mp_cpu cpu = {.pc = CODE, .sp = TOP};
    const unsigned selectors[] = {294, 5, 463, 153, 6, 464, 414, 399, 6};
    size_t requests = 0;
    mp_cpu_stop stop = MP_CPU_LIMIT;
    for (unsigned step = 0; step < 128; ++step) {
        stop = mp_cpu_run_mapped(&cpu, 1, fetch, read_data, store, &g);
        if (stop == MP_CPU_EXIT) break;
        if (stop == MP_CPU_LIMIT) continue;
        CHECK(stop == MP_CPU_SVC && requests < sizeof selectors / sizeof *selectors &&
              cpu.x[16] == selectors[requests]);
        mp_darwin_trap trap;
        mp_darwin_result result = cpu.x[16] == 294 ?
            mp_bootsvc_handle(&service, &cpu, stop, fetch, copyout, &g, &trap) :
            mp_darwinfiles_handle(&table, &cpu, stop, fetch, read_data, copyout, &g, &trap);
        CHECK(result == MP_DARWIN_RESUME && trap.raw_x16 == selectors[requests] &&
              trap.resume_pc == cpu.pc && trap.pc + 4 == cpu.pc);
        ++requests;
    }
    CHECK(stop == MP_CPU_EXIT && cpu.sp == TOP);
    CHECK(!memcmp(g.stack + 16, pages[0], PAGE));
    CHECK(g.stores == (mode == INVALID_SUFFIX ? 0u : 1u));
    CHECK(g.copies == (mode == MISSING || mode == INVALID_SUFFIX ? 1u : 2u));
    if (mode == MISSING || mode == BLOCKED || mode == INVALID_SUFFIX) {
        for (size_t i = 16 + PAGE; i < sizeof g.stack; ++i) CHECK(g.stack[i] == 0xa5);
    } else {
        CHECK(!memcmp(g.stack + 16 + PAGE, pages[1], files[1].length));
        if (mode == SHORT) CHECK(g.stack[sizeof g.stack - 1] == 0xa5);
    }
    if (mode == GOOD || mode == DIFFERENT_SUFFIX || mode == WRONG_UUID) {
        CHECK(requests == 9);
        for (unsigned i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i) CHECK(!table.fs.handles[i].id);
        mp_cachemeta_target target = {{1}, MP_CACHEMETA_ARM64E, 2, 1};
        target.uuid[15] = 0x81;
        const mp_cachemeta_file copies[] = {{g.stack + 16, PAGE}, {g.stack + 16 + PAGE, PAGE}};
        mp_cachemeta_report report;
        CHECK(mp_cachemeta_check(copies, 2, &target, &report) ==
              (mode == WRONG_UUID ? MP_CACHEMETA_UUID : MP_CACHEMETA_OK));
    }
    CHECK(cpu.x[0] == (mode == GOOD || mode == DIFFERENT_SUFFIX ? 42u : 64u));
    mp_darwinfiles_clear(&table);
    CHECK(!table.owner && !table.fs.count);
}

/* Dispatch through a freshly retired SVC for every ABI control as well. */
static void call(mp_darwinfiles *t, guest *g, uint64_t selector, uint64_t a, uint64_t b,
                 uint64_t n, uint64_t offset, int result) {
    mp_cpu c = {.pc = CODE + 24, .sp = TOP, .nzcv = 0xb0000000};
    c.x[0] = a; c.x[1] = b; c.x[2] = n; c.x[3] = offset; c.x[16] = selector;
    mp_cpu_stop stop = mp_cpu_run_mapped(&c, 1, fetch, NULL, NULL, g);
    CHECK(stop == MP_CPU_SVC);
    mp_cpu before;
    memcpy(&before, &c, sizeof c);
    mp_darwin_trap trap;
    mp_darwin_result status = mp_darwinfiles_handle(t, &c, stop, fetch, read_data, copyout, g, &trap);
    CHECK(trap.raw_x16 == selector);
    if (result == INT32_MIN) {
        CHECK(status == MP_DARWIN_UNSUPPORTED);
    } else {
        CHECK(status == MP_DARWIN_RESUME);
        before.x[0] = (uint64_t)(result < 0 ? -result : result);
        before.x[1] = 0;
        if (result >= 0) before.nzcv &= ~UINT32_C(0x20000000);
    }
    CHECK(!memcmp(&before, &c, sizeof c));
}

static void controls(void) {
    headers();
    mp_guestfs_file_t f = {OWNER, MEMBER, pages[0], PAGE};
    mp_darwinfiles t;
    guest g = {0};
    CHECK(!mp_darwinfiles_init(&t, 0, DIR, &f, 1));
    CHECK(!mp_darwinfiles_init(&t, OWNER + 1, DIR, &f, 1));
    CHECK(!mp_darwinfiles_init(&t, OWNER, "/Examples", &f, 1));
    CHECK(!mp_darwinfiles_init(&t, OWNER, "/Examples/Cach", &f, 1));
    CHECK(mp_darwinfiles_init(&t, OWNER, DIR, &f, 1));
    mp_cpu c = {.pc = CODE + 28};
    mp_darwin_trap trap = {.pc = 91};
    CHECK(mp_darwinfiles_handle(&t, &c, MP_CPU_LIMIT, fetch, read_data, copyout, &g, &trap)
          == MP_DARWIN_INVALID && trap.pc == 91);
    c.pc += 4;
    CHECK(mp_darwinfiles_handle(&t, &c, MP_CPU_SVC, fetch, read_data, copyout, &g, &trap)
          == MP_DARWIN_INVALID && trap.pc == 91);
    memcpy(g.stack, DIR, sizeof DIR);
    call(&t, &g, 5, STACK, 1, 0, 0, INT32_MIN); /* no writes */
    call(&t, &g, 5, STACK, 0, 1, 0, INT32_MIN);
    call(&t, &g, UINT64_C(0x100000005), STACK, 0, 0, 0, INT32_MIN);
    call(&t, &g, 5, 0, 0, 0, 0, -14);
    call(&t, &g, 5, UINT64_MAX, 0, 0, 0, -14);
    call(&t, &g, 398, STACK, 0, 0, 0, 3);
    call(&t, &g, 153, 3, FIRST, 32, 0, -21);
    memcpy(g.stack, "../other", 9);
    call(&t, &g, 463, 3, STACK, 0, 0, -22);
    memcpy(g.stack, "Cache64e", 9);
    call(&t, &g, 463, 3, STACK, 0, 0, 4);
    call(&t, &g, 463, 4, STACK, 0, 0, -20);
    call(&t, &g, 463, 5, STACK, 0, 0, -9);
    call(&t, &g, 153, 4, FIRST, PAGE + 1, 0, INT32_MIN);
    call(&t, &g, 153, 4, FIRST, UINT64_C(0x100000001), 0, INT32_MIN);
    call(&t, &g, 153, UINT64_C(0x100000004), FIRST, 1, 0, -9);
    call(&t, &g, 153, 4, FIRST, 1, UINT64_MAX, -22);
    call(&t, &g, 153, 4, UINT64_MAX, 2, 0, -14);
    call(&t, &g, 153, 4, 0, 0, 0, 0);
    call(&t, &g, 153, 4, 0, 1, PAGE, 0);
    call(&t, &g, 153, 4, FIRST, 1, PAGE + 1, 0);
    CHECK(!g.copies);
    call(&t, &g, 414, 4, SECOND, PAGE, 9, PAGE - 9);
    CHECK(g.copies == 1 && !memcmp(g.stack + SECOND - STACK, pages[0] + 9, PAGE - 9));
    call(&t, &g, 153, 4, TOP - 1, 64, PAGE - 1, 1);
    CHECK(g.stack[sizeof g.stack - 1] == pages[0][PAGE - 1]);
    call(&t, &g, 6, 3, 0, 0, 0, 0);
    call(&t, &g, 463, 3, STACK, 0, 0, -9);
    call(&t, &g, 6, 4, 0, 0, 0, 0);
    call(&t, &g, 6, 4, 0, 0, 0, -9);
    call(&t, &g, 153, 4, FIRST, 1, 0, -9);
    memset(g.stack, 'x', sizeof g.stack);
    call(&t, &g, 5, STACK, 0, 0, 0, -63);
    call(&t, &g, 5, TOP - 4, 0, 0, 0, -14);
    memcpy(g.stack + sizeof g.stack - sizeof MEMBER, MEMBER, sizeof MEMBER);
    for (int i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
        call(&t, &g, 5, TOP - sizeof MEMBER, 0, 0, 0, 5 + i);
    call(&t, &g, 5, TOP - sizeof MEMBER, 0, 0, 0, -24);
    call(&t, &g, 6, 5, 0, 0, 0, 0);
    t.fs.last_id = INT32_MAX - 2;
    call(&t, &g, 5, TOP - sizeof MEMBER, 0, 0, 0, -24);
    mp_darwinfiles_clear(&t);
    CHECK(mp_darwinfiles_handle(&t, &c, MP_CPU_SVC, fetch, read_data, copyout, &g, &trap)
          == MP_DARWIN_INVALID);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--emit"))
        return fwrite(code, 1, sizeof code, stdout) != sizeof code;
    CHECK(argc == 1);
    controls();
    for (enum mode i = GOOD; i <= INVALID_SUFFIX; ++i) run(i);
    puts("darwinfiles: 2 guest-selected split pairs and 5 rejected cases; two atomic 16 KiB reads");
    return 0;
}
