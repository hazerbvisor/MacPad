#include "mp_bootsvc.h"
#include "../guestdata/mp_guestdata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "bootsvc:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define TEXT UINT64_C(0x300000100)
#define STACK UINT64_C(0x700001000)
#define EVENT UINT32_C(0x1f001234)
#define TIMEBASE (UINT64_MAX - 88)
#define CARRY UINT32_C(0x20000000)

/* Original probe.s, checked independently by test.sh --assemble. */
static const uint32_t words[] = {
    0xd2801670,0x52824680,0x72a3e000,0xd4001001,
    0xb50002e0,0x92800b10,0x910003e0,0xd4001001,
    0xb5000260,0xb94003e4,0xb94007e5,0x51000484,
    0x510004a5,0x350001c4,0x350001a5,0xd2800e90,
    0xd2800000,0xd2800001,0x910023e2,0xd4001001,
    0xb50000e0,0xf94007e6,0xd4001001,0xb5000080,
    0xf94007e7,0xcb0600e0,0xd65f03c0,0x52800800,
    0xd65f03c0,
    0xd28024d0,0x910003e0,0xd4001001,0x54ffff63,
    0x51003001,0x35ffff21,0xf94003e0,0xd65f03c0
};
static uint8_t code[sizeof words];

static int fetch(void *m, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_fetch(m, a, b, n) == MP_GUESTDATA_OK;
}
static int read_data(void *m, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_read(m, a, b, n) == MP_GUESTDATA_OK;
}
static int write_data(void *m, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_write(m, a, b, n) == MP_GUESTDATA_OK;
}

static void setup(mp_guestdata_t *m, mp_bootsvc_t *s) {
    CHECK(mp_bootsvc_init(s));
    mp_guestdata_init(m);
    CHECK(mp_guestdata_add(m, TEXT, sizeof code, MP_GUESTDATA_RX, code) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(m, STACK, 16, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
}

static void run_guest(void) {
    mp_guestdata_t m;
    mp_bootsvc_t s;
    setup(&m, &s);
    mp_cpu c = {.pc = TEXT, .sp = STACK, .nzcv = 0xf0000000u};
    const uint64_t start = UINT64_C(0x12345678fffffff0);
    const int32_t ids[] = {179, -89, 116, 116};
    const uint64_t pcs[] = {12, 28, 76, 88};
    CHECK(mp_bootsvc_set_time(&s, start));
    for (size_t i = 0; i < 4; ++i) {
        mp_cpu_stop stop = mp_cpu_run_mapped(&c, 32, fetch, read_data, write_data, &m);
        CHECK(stop == MP_CPU_SVC && c.pc == TEXT + pcs[i] + 4);
        if (i == 3) CHECK(mp_bootsvc_set_time(&s, start + 42));
        mp_darwin_trap trap;
        CHECK(mp_bootsvc_handle(&s, &c, stop, fetch, write_data, &m, &trap) == MP_DARWIN_RESUME);
        CHECK(trap.pc == TEXT + pcs[i] && trap.resume_pc == c.pc && trap.number == ids[i]);
        CHECK(!c.x[0] && c.nzcv == 0xd0000000u && c.sp == STACK);
    }
    CHECK(mp_cpu_run_mapped(&c, 8, fetch, read_data, write_data, &m) == MP_CPU_EXIT);
    CHECK(c.pc == TEXT+104 && c.x[0] == 42 && c.x[6] == start && c.x[7] == start+42);
    CHECK(s.count == 1 && s.events[0].code == EVENT && s.events[0].ticks == start && !s.dropped);
}

static mp_cpu stopped(mp_guestdata_t *m, uint64_t selector, uint64_t a, uint64_t b, uint64_t c) {
    mp_cpu cpu = {.pc = TEXT+12, .sp = STACK, .x = {a,b,c,UINT64_MAX,UINT64_MAX},
                  .nzcv = 0xf0000000u, .tpidr_el0 = 99};
    cpu.x[16] = selector;
    CHECK(mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, m) == MP_CPU_SVC);
    return cpu;
}

static void unchanged(mp_guestdata_t *m, mp_bootsvc_t *s, mp_cpu c,
                      mp_cpu_stop stop, mp_darwin_result want) {
    uint8_t initial[sizeof c], original[sizeof *s], contents[sizeof *m];
    mp_darwin_trap trap = {.raw_x16 = 123, .pc = 456};
    memcpy(initial, &c, sizeof c);
    memcpy(original, s, sizeof *s);
    memcpy(contents, m, sizeof *m);
    CHECK(mp_bootsvc_handle(s, &c, stop, fetch, write_data, m, &trap) == want);
    CHECK(!memcmp(initial, &c, sizeof c) && !memcmp(original, s, sizeof *s));
    CHECK(!memcmp(contents, m, sizeof *m));
    if (want == MP_DARWIN_INVALID) CHECK(trap.raw_x16 == 123 && trap.pc == 456);
    else CHECK(trap.raw_x16 == c.x[16] && trap.pc == c.pc - 4);
}

static void failures(void) {
    mp_guestdata_t m;
    mp_bootsvc_t s;
    setup(&m, &s);
    const uint64_t unsupported[] = {
        0, 1, 4, 20, 178, 181, UINT64_MAX, UINT64_C(0xffffffff80000000),
        UINT64_C(0x1000000b3), UINT32_MAX-88
    };
    for (size_t i = 0; i < sizeof unsupported / sizeof unsupported[0]; ++i)
        unchanged(&m, &s, stopped(&m, unsupported[i], EVENT, 0, STACK),
                  MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 116, STACK, 0, STACK), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 116, 0, STACK, STACK), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 116, 0, 0, 0), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 179, 0, 0, 0), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 180, EVENT + (UINT64_C(1)<<32), 0, 0),
              MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    mp_cpu c = stopped(&m, 179, EVENT, 0, 0);
    unchanged(&m, &s, c, MP_CPU_LIMIT, MP_DARWIN_INVALID);
    c.pc += 4;
    unchanged(&m, &s, c, MP_CPU_SVC, MP_DARWIN_INVALID);
    c.pc -= 4;
    s.count = MP_BOOTSVC_CAPACITY + 1;
    unchanged(&m, &s, c, MP_CPU_SVC, MP_DARWIN_INVALID);
}

static int no_copyout(void *ctx, uint64_t a, uint8_t *bytes, size_t n) {
    (void)ctx; (void)a; (void)bytes; (void)n;
    CHECK(0);
    return 0;
}

static void cache_probe(void) {
    mp_guestdata_t m;
    mp_bootsvc_t s, other;
    mp_darwin_trap trap;
    setup(&m, &s);
    CHECK(mp_bootsvc_init(&other));
    uint8_t canary[8] = {0x34,0x12,0,0,0,0,0,0};
    CHECK(write_data(&m, STACK, canary, sizeof canary));
    mp_cpu c = {.pc = TEXT+0x74, .sp = STACK, .x = {0, 99, 42}, .nzcv = 0x90000000u};
    CHECK(mp_cpu_run_mapped(&c, 3, fetch, read_data, no_copyout, &m) == MP_CPU_SVC);
    CHECK(c.x[16] == 294 && c.x[0] == STACK && c.pc == TEXT+0x80);
    unchanged(&m, &s, c, MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    CHECK(!mp_bootsvc_set_empty_region(NULL, 1));
    CHECK(mp_bootsvc_set_empty_region(&s, 1));
    CHECK(!mp_bootsvc_set_empty_region(&s, -1) && !mp_bootsvc_set_empty_region(&s, 2));
    unchanged(&m, &other, c, MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, c, MP_CPU_FAULT, MP_DARWIN_INVALID);
    unchanged(&m, &s, stopped(&m, 294, 0, 0, 0), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, 294, UINT64_MAX, 0, 0), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    unchanged(&m, &s, stopped(&m, UINT64_C(0x100000126), STACK, 0, 0),
              MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
    CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, no_copyout, &m, &trap) == MP_DARWIN_RESUME);
    CHECK(trap.pc == TEXT+0x7c && trap.kind == MP_DARWIN_BSD && trap.number == 294);
    CHECK(c.pc == TEXT+0x80 && c.nzcv == 0xb0000000u && c.x[0] == 12 && !c.x[1] && c.x[2] == 42);
    CHECK(mp_cpu_run_mapped(&c, 5, fetch, read_data, no_copyout, &m) == MP_CPU_EXIT);
    CHECK(c.x[0] == 0x1234 && c.pc == TEXT+0x90);
    /* Even a non-writable output is untouched on the empty-region path. */
    c = stopped(&m, 294, TEXT, 0, 0);
    CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, no_copyout, &m, &trap) == MP_DARWIN_RESUME);
    CHECK(c.x[0] == 12 && !s.count && !s.dropped);
    CHECK(mp_bootsvc_set_empty_region(&s, 0));
    unchanged(&m, &s, stopped(&m, 294, STACK, 0, 0), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
}

static void clock_edges(void) {
    mp_guestdata_t m;
    mp_bootsvc_t s;
    mp_darwin_trap trap;
    setup(&m, &s);
    CHECK(!mp_bootsvc_init(NULL) && !mp_bootsvc_set_time(NULL, 1));
    CHECK(mp_bootsvc_set_time(&s, UINT64_MAX));
    CHECK(mp_bootsvc_set_time(&s, UINT64_MAX));
    CHECK(!mp_bootsvc_set_time(&s, 0) && s.ticks == UINT64_MAX);
    CHECK(mp_guestdata_add(&m, STACK+16, 8, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    const uint64_t bad[] = {TEXT, STACK+9, 888, UINT64_MAX-6};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        unchanged(&m, &s, stopped(&m, TIMEBASE, bad[i], 7, 8), MP_CPU_SVC, MP_DARWIN_UNSUPPORTED);
        mp_cpu c = stopped(&m, 116, 0, 0, bad[i]);
        uint8_t old[sizeof m];
        memcpy(old, &m, sizeof m);
        c.nzcv &= ~CARRY;
        CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, write_data, &m, &trap) == MP_DARWIN_RESUME);
        CHECK(c.x[0] == 14 && !c.x[1] && c.x[2] == bad[i] && c.nzcv == 0xf0000000u);
        CHECK(!memcmp(&m, old, sizeof m));
    }
    CHECK(mp_guestdata_add(&m, UINT64_MAX-7, 8, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    mp_cpu c = stopped(&m, TIMEBASE, UINT64_MAX-7, 9, 0);
    CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, write_data, &m, &trap) == MP_DARWIN_RESUME);
    CHECK(!c.x[0] && c.x[1] == 9 && c.nzcv == 0xf0000000u && trap.kind == MP_DARWIN_MACH);
    uint8_t actual[8], ratio[] = {1,0,0,0,1,0,0,0};
    CHECK(read_data(&m, UINT64_MAX-7, actual, 8) && !memcmp(actual, ratio, 8));
}

static void trace_bounds(void) {
    mp_guestdata_t m;
    mp_bootsvc_t s;
    mp_darwin_trap trap;
    setup(&m, &s);
    for (unsigned i = 0; i < MP_BOOTSVC_CAPACITY+3; ++i) {
        CHECK(mp_bootsvc_set_time(&s, i));
        mp_cpu c = stopped(&m, 179+(i&1), EVENT+i, UINT64_MAX, UINT64_MAX);
        CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, NULL, &m, &trap) == MP_DARWIN_RESUME);
        CHECK(!c.x[0] && !c.x[1] && c.x[2] == UINT64_MAX && c.nzcv == 0xd0000000u);
    }
    CHECK(s.count == MP_BOOTSVC_CAPACITY && s.dropped == 3);
    for (unsigned i = 0; i < s.count; ++i)
        CHECK(s.events[i].ticks == i && s.events[i].code == EVENT+i);
    s.dropped = UINT32_MAX;
    mp_cpu c = stopped(&m, 180, EVENT, 0, 0);
    CHECK(mp_bootsvc_handle(&s, &c, MP_CPU_SVC, fetch, NULL, &m, &trap) == MP_DARWIN_RESUME);
    CHECK(s.dropped == UINT32_MAX);
}

int main(int argc, char **argv) {
    for (size_t i = 0; i < sizeof code; ++i)
        code[i] = (uint8_t)(words[i/4] >> (8*(i%4)));
    if (argc == 2 && !strcmp(argv[1], "--emit"))
        return fwrite(code, 1, sizeof code, stdout) != sizeof code;
    CHECK(argc == 1);
    run_guest();
    cache_probe();
    failures();
    clock_edges();
    trace_bounds();
    puts("PASS: interpreted boot marker, virtual timebase and delta 42; empty shared region, bounded trace and unsupported-stop checks");
    return 0;
}
