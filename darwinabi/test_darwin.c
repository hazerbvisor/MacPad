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
#define PLATFORM UINT64_C(0x80000000)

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

static void thread_data(mapping *m) {
    mp_darwin_guest guest, initial;
    CHECK(mp_darwin_init(&guest, 73));
    memcpy(&initial, &guest, sizeof initial);
    mp_cpu cpu = {.sp = DATA + 128, .tpidr_el0 = 55, .nzcv = 0xf0000000};
    cpu.x[1] = 99;
    const struct {
        uint64_t selector, op, arg, base;
        mp_darwin_result result;
    } cases[] = {
        {PLATFORM, 3, 99, DATA, MP_DARWIN_RESUME}, /* Unbound. */
        {PLATFORM, 2, DATA, DATA, MP_DARWIN_RESUME},
        {PLATFORM, 2, DATA + 16, DATA, MP_DARWIN_UNSUPPORTED}, /* Peer's area. */
        {PLATFORM, 2, DATA + 1, DATA, MP_DARWIN_UNSUPPORTED},
        {PLATFORM, 2, (uint32_t)DATA, DATA, MP_DARWIN_UNSUPPORTED},
        {PLATFORM, 4, 0, DATA, MP_DARWIN_UNSUPPORTED},
        {PLATFORM, UINT64_C(0x100000002), 0, DATA, MP_DARWIN_UNSUPPORTED},
        {PLATFORM, UINT64_C(0x100000003), 0, DATA, MP_DARWIN_UNSUPPORTED},
        {UINT64_C(0xffffffff80000000), 2, 0, DATA, MP_DARWIN_UNSUPPORTED},
        {20, 2, 0, DATA, MP_DARWIN_UNSUPPORTED}, /* BSD is a separate route. */
        {PLATFORM, 3, 0, DATA + 16, MP_DARWIN_INVALID}, /* Stale context. */
        {PLATFORM, 3, 0, DATA, MP_DARWIN_RESUME},
        {PLATFORM, 2, 0, DATA, MP_DARWIN_RESUME}, /* Clear. */
        {PLATFORM, 3, 123, DATA, MP_DARWIN_RESUME},
        {PLATFORM, 2, 0, 0, MP_DARWIN_INVALID},
        {PLATFORM, 2, DATA + 1, DATA + 1, MP_DARWIN_INVALID},
        {PLATFORM, 2, UINT64_MAX - 7, UINT64_MAX - 7, MP_DARWIN_INVALID},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        cpu.pc = CODE;
        cpu.x[0] = cases[i].arg;
        cpu.x[3] = cases[i].op;
        cpu.x[16] = cases[i].selector;
        mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, m);
        CHECK(stop == MP_CPU_SVC && cpu.pc == CODE + 4);
        mp_cpu expected;
        memcpy(&expected, &cpu, sizeof cpu);
        mp_darwin_trap t = {.pc = 123};
        CHECK(mp_darwin_handle_tsd(&guest, &cpu, stop, fetch, m, cases[i].base, &t)
              == cases[i].result);
        if (cases[i].result == MP_DARWIN_INVALID) {
            CHECK(t.pc == 123);
        } else {
            CHECK(t.pc == CODE && t.resume_pc == cpu.pc && t.raw_x16 == cases[i].selector);
            if (cases[i].result == MP_DARWIN_RESUME) {
                CHECK(t.kind == MP_DARWIN_PLATFORM && t.number == INT32_MIN);
                if (cases[i].op == 2) expected.tpidrro_el0 = cases[i].arg;
                else expected.x[0] = expected.tpidrro_el0;
            }
        }
        CHECK(!memcmp(&expected, &cpu, sizeof cpu) && !memcmp(&guest, &initial, sizeof guest));
    }
    cpu.x[0] = DATA;
    cpu.x[3] = 2;
    cpu.x[16] = PLATFORM;
    mp_darwin_trap t = {.pc = 123};
    CHECK(mp_darwin_handle_tsd(&guest, &cpu, MP_CPU_LIMIT, fetch, m, DATA, &t)
          == MP_DARWIN_INVALID);
    m->text[1] = 0;
    CHECK(mp_darwin_handle_tsd(&guest, &cpu, MP_CPU_SVC, fetch, m, DATA, &t)
          == MP_DARWIN_INVALID);
    m->text[1] = 0x10;
    guest.exited = 1;
    CHECK(mp_darwin_handle_tsd(&guest, &cpu, MP_CPU_SVC, fetch, m, DATA, &t)
          == MP_DARWIN_INVALID);
    CHECK(t.pc == 123 && !cpu.tpidrro_el0);
    guest.exited = 0;
    CHECK(step(m, &guest, &cpu, &t) == MP_DARWIN_UNSUPPORTED && !cpu.tpidrro_el0);
    puts("darwinabi: opt-in thread base set/get/clear; aliases, stale and foreign bases rejected");
}

static void linked_threads(mp_image *im) {
    const uint64_t seed[] = {UINT64_C(0x12481248fedcba98), UINT64_C(0x8765432100000001)};
    mp_cpu threads[2] = {0};
    mp_darwin_guest guest;
    CHECK(mp_darwin_init(&guest, 75) && im->data_size == 32);
    /* Both contexts share the same image. Switch after each real guest SVC. */
    for (unsigned phase = 0; phase < 3; ++phase) {
        for (unsigned i = 0; i < 2; ++i) {
            mp_cpu *cpu = &threads[i];
            const uint64_t base = im->data_addr + 16 * i;
            if (!phase) {
                cpu->pc = im->entry;
                cpu->x[0] = base;
                cpu->x[1] = seed[i];
                cpu->x[5] = 2;
                cpu->nzcv = CARRY;
                cpu->tpidr_el0 = i + 1;
            }
            const mp_cpu_stop stop = mp_cpu_run_mapped(cpu, 16, mp_image_fetch,
                                                        mp_image_read, mp_image_write, im);
            if (phase < 2) {
                CHECK(stop == MP_CPU_SVC && cpu->x[3] == 2 + phase);
                CHECK(cpu->x[0] == (phase ? 0 : base) && cpu->x[2] == 0);
                mp_darwin_trap t;
                CHECK(mp_darwin_handle_tsd(&guest, cpu, stop, mp_image_fetch, im, base, &t)
                      == MP_DARWIN_RESUME);
                CHECK(t.kind == MP_DARWIN_PLATFORM && cpu->x[0] == base);
            } else {
                CHECK(stop == MP_CPU_EXIT && cpu->x[0] == seed[i] && cpu->x[2] == base);
            }
            CHECK(cpu->tpidrro_el0 == base && cpu->tpidr_el0 == i + 1 &&
                  cpu->x[1] == seed[i] && cpu->nzcv == CARRY);
        }
    }
    /* A valid binding does not override the absence of a write callback. */
    mp_cpu blocked = {.pc = im->entry, .x = {im->data_addr, 99, 0, 0, 0, 2}};
    mp_darwin_trap t;
    mp_cpu_stop stop = mp_cpu_run_mapped(&blocked, 16, mp_image_fetch, mp_image_read, NULL, im);
    CHECK(mp_darwin_handle_tsd(&guest, &blocked, stop, mp_image_fetch, im, im->data_addr, &t)
          == MP_DARWIN_RESUME);
    CHECK(mp_cpu_run_mapped(&blocked, 16, mp_image_fetch, mp_image_read, NULL, im) == MP_CPU_FAULT);
    CHECK(blocked.pc == t.resume_pc + 4 && blocked.x[2] == im->data_addr);
    uint8_t bytes[32];
    CHECK(mp_image_read(im, im->data_addr, bytes, sizeof bytes));
    for (unsigned i = 0; i < 2; ++i)
        for (unsigned b = 0; b < 8; ++b)
            CHECK(!bytes[16 * i + b] && bytes[16 * i + 8 + b] == (uint8_t)(seed[i] >> (b * 8)));
    puts("darwinabi: linked ARM64 guest set and read two independent thread bases across SVCs");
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
    linked_threads(&im);
    mp_image_close(&im);
    puts("darwinabi: linked ARM64 probe read PID, wrote four guest bytes, exited 42; Mach -28 stopped");
}

int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 2);
    mapping m = {.text = {0x01, 0x10, 0x00, 0xd4}};
    selectors(&m);
    thread_data(&m);
    output(&m);
    if (argc == 2) linked(argv[1]);
    return 0;
}
