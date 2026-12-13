#include "mp_darwin.h"
#include "../image/mp_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)
#define CODE UINT64_C(0x100002000)
#define DATA UINT64_C(0x210000000)
#define CARRY UINT32_C(0x20000000)

typedef struct {
    uint8_t text[4], data[MP_DARWIN_CAPACITY];
    int reads;
} mapping;

static int fetch(void *opaque, uint64_t va, uint8_t *out, size_t n) {
    const mapping *m = opaque;
    if (va != CODE || n != 4) return 0;
    memcpy(out, m->text, n);
    return 1;
}

static int read_data(void *opaque, uint64_t va, uint8_t *out, size_t n) {
    mapping *m = opaque;
    ++m->reads;
    if (va != DATA || n > sizeof m->data) return 0;
    memcpy(out, m->data, n);
    return 1;
}

static mp_darwin_result step(mapping *m, mp_darwin_guest *g, mp_cpu *cpu,
                             mp_darwin_trap *trap) {
    cpu->pc = CODE;
    const mp_cpu_stop stop = mp_cpu_run_mapped(cpu, 1, fetch, read_data, NULL, m);
    CHECK(stop == MP_CPU_SVC && cpu->pc == CODE + 4);
    return mp_darwin_handle(g, cpu, stop, fetch, read_data, m, trap);
}

static void selectors(mapping *m) {
    mp_darwin_guest guest;
    CHECK(mp_darwin_init(&guest, 73));
    CHECK(!mp_darwin_init(&guest, 0) && !mp_darwin_init(&guest, UINT32_MAX));
    static const struct {
        uint64_t raw;
        int32_t number;
        mp_darwin_kind kind;
    } cases[] = {
        {0, 0, MP_DARWIN_INDIRECT}, {2, 2, MP_DARWIN_BSD},
        {UINT32_MAX - 27, -28, MP_DARWIN_MACH}, {UINT64_MAX - 27, -28, MP_DARWIN_MACH},
        {UINT64_MAX, -1, MP_DARWIN_MACH}, {0x80000000u, INT32_MIN, MP_DARWIN_PLATFORM},
        {UINT64_C(0xffffffff80000000), INT32_MIN, MP_DARWIN_PLATFORM},
        {UINT64_C(0x100000004), 4, MP_DARWIN_BSD}, {0x10014, 0x10014, MP_DARWIN_BSD},
        {UINT64_C(0x100000001), 1, MP_DARWIN_BSD}, {INT32_MAX, INT32_MAX, MP_DARWIN_BSD}
    };
    mp_darwin_guest before;
    memcpy(&before, &guest, sizeof before);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        mp_cpu cpu = {.pc = CODE + 4, .x = {20, DATA, 2}, .nzcv = CARRY};
        cpu.x[16] = cases[i].raw;
        mp_cpu snapshot;
        memcpy(&snapshot, &cpu, sizeof cpu);
        mp_darwin_trap trap;
        CHECK(step(m, &guest, &cpu, &trap) == MP_DARWIN_UNSUPPORTED);
        CHECK(trap.kind == cases[i].kind && trap.raw_x16 == cases[i].raw &&
              trap.number == cases[i].number && trap.pc == CODE && trap.resume_pc == cpu.pc);
        CHECK(!memcmp(&snapshot, &cpu, sizeof cpu) && !memcmp(&guest, &before, sizeof guest));
    }
    CHECK(!m->reads);
    mp_cpu cpu = {.pc = CODE + 4};
    mp_darwin_trap trap = {.pc = 123};
    CHECK(!mp_darwin_decode(&cpu, MP_CPU_LIMIT, fetch, m, &trap));
    CHECK(!mp_darwin_decode(&cpu, MP_CPU_SVC, NULL, m, &trap));
    m->text[1] = 0; /* SVC #0, not SVC #0x80. */
    CHECK(!mp_darwin_decode(&cpu, MP_CPU_SVC, fetch, m, &trap));
    m->text[1] = 0x10;
    uint64_t invalid[] = {0, 1, 2, 3, CODE + 3, CODE + 8, UINT64_MAX};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        cpu.pc = invalid[i];
        CHECK(mp_darwin_handle(&guest, &cpu, MP_CPU_SVC, fetch, NULL, m, &trap)
              == MP_DARWIN_INVALID);
    }
    CHECK(trap.pc == 123 && !memcmp(&guest, &before, sizeof guest));
    puts("darwinabi: signed selectors, unsupported aliases and retired instruction PC passed");
}

static void output(mapping *m) {
    mp_darwin_guest g;
    mp_darwin_trap trap;
    CHECK(mp_darwin_init(&g, 73));
    mp_cpu cpu = {.nzcv = 0xf0000000, .sp = 0x8000, .tpidr_el0 = 55};
    cpu.x[16] = 20;
    CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_RESUME);
    CHECK(cpu.x[0] == 73 && !cpu.x[1] && cpu.nzcv == 0xd0000000);
    CHECK(cpu.sp == 0x8000 && cpu.tpidr_el0 == 55 && cpu.pc == CODE + 4);
    cpu.x[16] = 4;
    const struct { uint64_t fd, addr, length, error; } errors[] = {
        {0, DATA, 1, 9}, {3, DATA, 1, 9}, {UINT64_C(0x100000001), DATA, 1, 9},
        {1, UINT64_MAX, 2, 14}, {2, DATA, UINT64_MAX, 28}, {2, DATA + 1, 3, 14}
    };
    for (size_t i = 0; i < sizeof errors / sizeof *errors; ++i) {
        cpu.x[0] = errors[i].fd;
        cpu.x[1] = errors[i].addr;
        cpu.x[2] = errors[i].length;
        CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_RESUME);
        CHECK(cpu.x[0] == errors[i].error && !cpu.x[1] && cpu.nzcv == 0xf0000000);
        CHECK(!g.out.size && !g.err.size);
    }
    CHECK(m->reads == 1);
    cpu.x[0] = 1;
    cpu.x[1] = UINT64_MAX;
    cpu.x[2] = 0;
    CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_RESUME);
    CHECK(!cpu.x[0] && !(cpu.nzcv & CARRY) && m->reads == 1);
    for (size_t i = 0; i < sizeof m->data; ++i) m->data[i] = (uint8_t)i;
    for (int fd = 1; fd <= 2; ++fd) {
        cpu.x[0] = (uint64_t)fd;
        cpu.x[1] = DATA;
        cpu.x[2] = fd == 1 ? 4 : MP_DARWIN_CAPACITY;
        CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_RESUME);
        CHECK(cpu.x[0] == cpu.x[2] && !cpu.x[1] && !(cpu.nzcv & CARRY));
    }
    cpu.x[0] = 2;
    cpu.x[1] = DATA;
    cpu.x[2] = 1;
    CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_RESUME);
    CHECK(cpu.x[0] == 28 && (cpu.nzcv & CARRY) && m->reads == 3);
    CHECK(g.out.size == 4 && g.err.size == MP_DARWIN_CAPACITY);
    CHECK(!memcmp(g.out.bytes, m->data, 4) && !memcmp(g.err.bytes, m->data, g.err.size));
    cpu.x[16] = 1;
    cpu.x[0] = 0x12a;
    CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_EXITED);
    CHECK(g.exited && g.status == 42 && cpu.x[0] == 0x12a);
    cpu.x[16] = 20;
    CHECK(step(m, &g, &cpu, &trap) == MP_DARWIN_INVALID && trap.number == 1);
    CHECK(g.exited && g.status == 42 && cpu.x[0] == 0x12a);
    puts("darwinabi: virtual PID, bounded binary output, errno/C and terminal exit passed");
}

/* Run the generated fixture through the bounded interpreter, never as native code. */
static void linked(const char *path) {
    FILE *f = fopen(path, "rb");
    CHECK(f);
    uint8_t bytes[65536];
    size_t n = fread(bytes, 1, sizeof bytes, f);
    CHECK(feof(f) && !ferror(f) && !fclose(f));
    mp_image im;
    CHECK(mp_image_open(&im, bytes, n, 0x4000) && im.filetype == MP_IMAGE_EXECUTE);
    CHECK(!im.dependency_count && !im.bind.size && !im.rebase.size && !im.chained.size);
    mp_image_seal(&im);
    const int expected[] = {20, 4, 1, -28};
    const unsigned offsets[] = {8, 40, 64, 80};
    mp_cpu cpu = {.pc = im.entry, .nzcv = CARRY};
    mp_darwin_guest g;
    CHECK(mp_darwin_init(&g, 73));
    for (size_t i = 0; i < 4; ++i) {
        if (i == 3) {
            CHECK(g.exited && g.status == 42 && !g.err.size && g.out.size == 4 &&
                  !memcmp(g.out.bytes, "ok!\n", 4));
            CHECK(mp_darwin_init(&g, 74));
            cpu = (mp_cpu){.pc = im.entry};
            cpu.x[5] = 1;
        }
        mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, 32, mp_image_fetch, mp_image_read, NULL, &im);
        mp_darwin_trap t;
        mp_darwin_result r = mp_darwin_handle(&g, &cpu, stop, mp_image_fetch, mp_image_read, &im, &t);
        CHECK(r == (i < 2 ? MP_DARWIN_RESUME : i == 2 ? MP_DARWIN_EXITED : MP_DARWIN_UNSUPPORTED));
        CHECK(t.number == expected[i] && t.pc == im.entry + offsets[i] &&
              t.resume_pc == t.pc + 4 && cpu.pc == t.resume_pc);
        CHECK(t.kind == (i == 3 ? MP_DARWIN_MACH : MP_DARWIN_BSD));
        CHECK(!(cpu.nzcv & CARRY));
    }
    CHECK(!g.exited && !g.out.size && !g.err.size);
    mp_image_close(&im);
    puts("darwinabi: linked ARM64 probe read PID, wrote four guest bytes, exited 42; Mach -28 stopped");
}

int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 2);
    mapping m = {.text = {0x01, 0x10, 0x00, 0xd4}};
    selectors(&m);
    output(&m);
    if (argc == 2) linked(argv[1]);
    return 0;
}
