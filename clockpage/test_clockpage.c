#include "mp_clockpage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "clockpage:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define TEXT UINT64_C(0x300000100)
#define BASE UINT64_C(0xfffffc000)

/* Checked against our own probe.s by test.sh --assemble. */
static const uint32_t words[] = {
    0xd2980009, 0xf2bfffe9, 0xf2c001e9, 0x3942452a,
    0x3500016a, 0xf9404d2b, 0x3942412a, 0x3500010a,
    0x12800050, 0xd4001001, 0xf9404d2c, 0xca0c016d,
    0xb5ffff2d, 0x8b0b0000, 0xd65f03c0, 0xd53be040,
    0xd65f03c0, 0xf9004d20, 0xf9404520
};
static uint8_t text[sizeof words];

static int fetch(void *ctx, uint64_t a, uint8_t *bytes, size_t n) {
    (void)ctx;
    if (n != 4 || a < TEXT || a - TEXT > sizeof text - 4 || a % 4) return 0;
    memcpy(bytes, text + (a - TEXT), n);
    return 1;
}

static mp_cpu_stop run(mp_clockpage_t *page, mp_cpu *cpu) {
    return mp_cpu_run_mapped(cpu, 20, fetch, mp_clockpage_read, NULL, page);
}

static void service(mp_clockpage_t *page, mp_cpu *cpu) {
    mp_darwin_trap t;
    mp_cpu_stop stop = run(page, cpu);
    CHECK(stop == MP_CPU_SVC && cpu->pc == TEXT + 40 && cpu->x[16] == 0xfffffffdu);
    mp_cpu expected;
    memcpy(&expected, cpu, sizeof expected);
    expected.x[0] = page->absolute;
    CHECK(mp_clockpage_handle(page, cpu, stop, fetch, page, &t) == MP_DARWIN_RESUME);
    CHECK(t.pc == TEXT + 36 && t.resume_pc == cpu->pc && t.number == -3 &&
          t.kind == MP_DARWIN_MACH && t.raw_x16 == 0xfffffffdu);
    CHECK(!memcmp(&expected, cpu, sizeof expected));
}

static void sample(int retry) {
    mp_clockpage_t page = {0};
    mp_cpu cpu = { .pc = TEXT, .sp = 0x1230, .nzcv = 0xb0000000u,
                   .x = {99, 88}, .tpidr_el0 = 77 };
    cpu.x[16] = UINT64_MAX;
    const uint64_t initial = UINT64_C(0x12345678fffffff0);
    CHECK(mp_clockpage_update(&page, initial, 16));
    service(&page, &cpu);
    CHECK(cpu.x[9] == BASE && cpu.x[11] == 16 && cpu.x[0] == initial);
    if (retry) {
        /* Advance *between* samples. If the guest failed to retry, it would
         * return the old X0, not the new absolute tick plus the new offset. */
        CHECK(mp_clockpage_update(&page, initial + 17, 25));
        service(&page, &cpu);
        CHECK(cpu.x[11] == 25 && cpu.x[0] == initial + 17);
    }
    CHECK(run(&page, &cpu) == MP_CPU_EXIT && cpu.pc == TEXT + 56);
    CHECK(cpu.x[0] == initial + (retry ? 42 : 16));
    CHECK(cpu.x[1] == 88 && cpu.nzcv == 0xb0000000u && cpu.tpidr_el0 == 77);
}

static void bounds(void) {
    mp_clockpage_t page = {0}, other = {0};
    uint8_t b[8], expected[8] = {8,7,6,5,4,3,2,1}, zero[8] = {0};
    const uint64_t sleep = UINT64_C(0x0102030405060708);
    CHECK(!mp_clockpage_update(NULL, 0, 0));
    CHECK(mp_clockpage_update(&page, 3, sleep));
    CHECK(mp_clockpage_update(&page, 3, sleep));
    CHECK(!mp_clockpage_update(&page, 2, sleep + 1));
    CHECK(!mp_clockpage_update(&page, 4, sleep - 1));
    CHECK(!mp_clockpage_update(&page, UINT64_MAX - sleep + 1, sleep));
    CHECK(page.absolute == 3 && page.sleep == sleep);
    CHECK(mp_clockpage_update(&page, UINT64_MAX - sleep, sleep));
    CHECK(mp_clockpage_read(&page, BASE + 0x98, b, 8) && !memcmp(b, expected, 8));
    CHECK(mp_clockpage_read(&other, BASE + 0x98, b, 8) && !memcmp(b, zero, 8));
    for (unsigned i = 0x90; i <= 0x91; ++i) {
        b[0] = 9;
        CHECK(mp_clockpage_read(&page, BASE + i, b, 1) && !b[0]);
    }
    memcpy(b, expected, 8);
    CHECK(!mp_clockpage_read(&page, BASE + 0x90, NULL, 1));
    CHECK(!mp_clockpage_read(NULL, BASE + 0x91, b, 1));
    CHECK(!mp_clockpage_read(&page, UINT64_MAX - 3, b, 8));
    CHECK(!mp_clockpage_read(&page, BASE + 0x98, b, SIZE_MAX));
    for (unsigned i = 0; i < 4096; ++i) {
        for (unsigned n = 0; n <= 9; ++n) {
            if ((n == 1 && (i == 0x90 || i == 0x91)) || (n == 8 && i == 0x98)) continue;
            CHECK(!mp_clockpage_read(&page, BASE + i, b, n));
        }
    }
    page.absolute++;
    CHECK(!mp_clockpage_read(&page, BASE + 0x98, b, 8) && !memcmp(b, expected, 8));
    CHECK(!mp_clockpage_update(&page, 0, 0));
}

static void traced_bounds(void) {
    mp_clockpage_t page = {42, 17};
    const uint64_t status = BASE + 0x100;
    uint8_t bytes[16], expected[16];
    /* Preserve the strict clock-only policy. The opt-in callback adds
     * exactly one span and must not write any prefix on rejection. */
    for (unsigned i = 0; i < 16384; ++i) {
        for (size_t n = 0; n <= sizeof bytes; ++n) {
            memset(bytes, 0x5a, sizeof bytes);
            memset(expected, 0x5a, sizeof expected);
            int allowed = mp_clockpage_read(&page, BASE + i, expected, n);
            if (BASE + i == status && n == 4) {
                CHECK(!allowed);
                expected[0] = 1;
                expected[1] = expected[2] = expected[3] = 0;
                allowed = 1;
            }
            CHECK(mp_clockpage_read_traced(&page, BASE + i, bytes, n) == allowed);
            CHECK(!memcmp(bytes, expected, sizeof bytes));
        }
    }
    CHECK(!mp_clockpage_read_traced(NULL, status, bytes, 4));
    CHECK(!mp_clockpage_read_traced(&page, status, NULL, 4));
    CHECK(!mp_clockpage_read_traced(&page, status, bytes, SIZE_MAX));
    CHECK(!mp_clockpage_read_traced(&page, UINT64_MAX - 1, bytes, 4));
    CHECK(page.absolute == 42 && page.sleep == 17);
    page.absolute = UINT64_MAX;
    CHECK(!mp_clockpage_read_traced(&page, status, bytes, 4));
    CHECK(!memcmp(bytes, expected, sizeof bytes));
}

static void refusal(void) {
    mp_clockpage_t page = {37,5};
    mp_cpu cpu = {.pc = TEXT, .x = {9,8}};
    CHECK(run(&page, &cpu) == MP_CPU_SVC);
    const uint64_t rejected[] = {0, 116, UINT64_MAX-2, 0xfffffffc,
                                UINT64_C(0x1fffffffd), UINT64_MAX-88};
    mp_darwin_trap t;
    for (size_t i = 0; i < sizeof rejected/sizeof rejected[0]; ++i) {
        cpu.x[16] = rejected[i];
        mp_cpu saved;
        memcpy(&saved, &cpu, sizeof saved);
        CHECK(mp_clockpage_handle(&page, &cpu, MP_CPU_SVC, fetch, &page, &t)
              == MP_DARWIN_UNSUPPORTED);
        CHECK(t.raw_x16 == rejected[i] && !memcmp(&saved, &cpu, sizeof saved));
    }
    cpu.x[16] = MP_CLOCKPAGE_ABSTIME;
    t.raw_x16 = 99;
    CHECK(mp_clockpage_handle(&page, &cpu, MP_CPU_LIMIT, fetch, &page, &t)
          == MP_DARWIN_INVALID);
    CHECK(mp_clockpage_handle(NULL, &cpu, MP_CPU_SVC, fetch, &page, &t)
          == MP_DARWIN_INVALID);
    cpu.pc += 4;
    CHECK(mp_clockpage_handle(&page, &cpu, MP_CPU_SVC, fetch, &page, &t)
          == MP_DARWIN_INVALID);
    CHECK(t.raw_x16 == 99 && cpu.x[0] == 9);
    const uint64_t targets[] = {TEXT+60, TEXT+68, TEXT+72, BASE+0x98};
    for (unsigned i = 0; i < 4; ++i) {
        cpu.pc = targets[i];
        CHECK(run(&page, &cpu) == (i == 0 ? MP_CPU_UNSUPPORTED : MP_CPU_FAULT));
        CHECK(cpu.pc == targets[i] && cpu.x[0] == 9 && page.absolute == 37 && page.sleep == 5);
    }
}

int main(int argc, char **argv) {
    for (size_t i = 0; i < sizeof text; ++i)
        text[i] = (uint8_t)(words[i/4] >> (8*(i%4)));
    if (argc == 2 && !strcmp(argv[1], "--emit"))
        return fwrite(text, 1, sizeof text, stdout) != sizeof text;
    CHECK(argc == 1);
    sample(0);
    sample(1);
    bounds();
    traced_bounds();
    refusal();
    puts("PASS: guest continuous-time fallback, changed-base retry (+42), exact clock/trace fields and denied hardware access");
    return 0;
}
