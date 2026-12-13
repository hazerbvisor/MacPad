#define _POSIX_C_SOURCE 200809L
#include "mp_cpu.h"
#include "mp_native.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { BASE = 0x10000, STEPS = 131072, SAMPLES = 9 };
enum path { INTERPRET, OBSERVE, NATIVE, PATHS };
enum layout { LOOP, REPEAT, DISTINCT };
typedef struct {
    const char *name;
    unsigned stride; /* Arithmetic words plus one interpreted CBNZ. */
    enum layout layout;
} workload;

static const workload cases[] = {
    {"loop3", 4, LOOP}, {"loop31", 32, LOOP}, {"loop63", 64, LOOP},
    {"repeat31", 32, REPEAT}, {"distinct31", 32, DISTINCT}
};

typedef struct {
    uint8_t code[4 * (STEPS + 1)];
    size_t size, fetched;
    mp_cpu initial, expected;
} program;

typedef struct {
    mp_native *native;
    size_t block_bytes, calls, accepted;
    int invalid;
} counter;

typedef struct {
    double ns[PATHS][SAMPLES], observer_delta[SAMPLES];
    uint64_t checksum;
    int native_covered;
} result;

static void emit(program *p, uint32_t word) {
    for (unsigned b = 0; b < 4; ++b)
        p->code[p->size++] = (uint8_t)(word >> (b * 8));
}

/* A fixed total budget. Branches in the linear streams target the next
   instruction; only the distinct stream changes block bytes on every call. */
static void prepare(program *p, const workload *w, unsigned trial) {
    unsigned blocks = STEPS / w->stride;
    unsigned pairs = (w->stride - 2) / 2;
    p->size = 0;
    p->initial = (mp_cpu){
        .x = {UINT64_MAX - 71u * trial, blocks, 97u * trial},
        .pc = BASE, .sp = 0x8000, .nzcv = 0xa0000000u, .tpidr_el0 = 0x9988
    };
    p->expected = p->initial;
    for (unsigned i = 0; i < blocks; ++i) {
        int encode = w->layout != LOOP || !i;
        for (unsigned j = 0; j < pairs; ++j) {
            unsigned add = 3;
            if (w->layout == DISTINCT && j == 0) add = i; /* 0..4095 */
            if (w->layout == DISTINCT && j == 1) add = 128 + trial;
            if (encode) {
                emit(p, 0x91000000u | (add << 10)); /* ADD X0,X0,#add */
                emit(p, 0x8b000042u);               /* ADD X2,X2,X0 */
            }
            /* Untimed oracle, including unsigned wraparound. */
            p->expected.x[0] += add;
            p->expected.x[2] += p->expected.x[0];
        }
        if (encode) {
            emit(p, 0xd1000421u); /* SUB X1,X1,#1 */
            unsigned delta = w->layout == LOOP ? 1u - w->stride : 1u;
            emit(p, 0xb5000001u | ((delta & 0x7ffffu) << 5)); /* CBNZ X1 */
        }
    }
    p->expected.x[1] = 0;
    p->expected.pc = BASE + p->size;
    emit(p, 0xd65f03c0u); /* RET */
}

static int fetch(void *context, uint64_t address, uint8_t *bytes, size_t size) {
    program *p = context;
    if (address < BASE || address - BASE > p->size - 4 || size != 4)
        return 0;
    memcpy(bytes, p->code + (size_t)(address - BASE), 4);
    ++p->fetched;
    return 1;
}

/* The portable observer always declines, so only the interpreter retires
   those blocks. It never generates, caches or executes native code. */
static int counted(void *context, mp_cpu *cpu, const uint8_t *text, size_t size) {
    counter *c = context;
    ++c->calls;
    if (size != c->block_bytes) { c->invalid = 1; return 0; }
    if (!c->native || mp_native_backend(c->native, cpu, text, size) != 1) return 0;
    ++c->accepted;
    return 1;
}

static int now(uint64_t *ns) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    *ns = (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
    return 1;
}

/* 1 = verified, 0 = incomplete native coverage, -1 = incorrect or untimed. */
static int sample(program *p, const workload *w, enum path path,
                  mp_native *native, double *ns, uint64_t *checksum) {
    mp_cpu cpu = p->initial;
    counter c = {.native = path == NATIVE ? native : NULL,
                 .block_bytes = 4 * (w->stride - 1)};
    p->fetched = 0;
    uint64_t before = native ? mp_native_run_count(native) : 0, start, end;
    if (!now(&start)) return -1;
    mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(
        &cpu, STEPS + 1, fetch, NULL, NULL, p, path == INTERPRET ? NULL : counted, &c);
    if (!now(&end) || end <= start) return -1;
    uint64_t after = native ? mp_native_run_count(native) : 0;
    const mp_cpu *e = &p->expected;
    if (stop != MP_CPU_EXIT || p->fetched != STEPS + 1 ||
        memcmp(cpu.x, e->x, sizeof cpu.x) || cpu.pc != e->pc || cpu.sp != e->sp ||
        cpu.nzcv != e->nzcv || cpu.tpidr_el0 != e->tpidr_el0 ||
        c.invalid || c.calls != (path == INTERPRET ? 0 : STEPS / w->stride) ||
        after < before || after - before != c.accepted)
        return -1;
    if (path == NATIVE && c.accepted != c.calls) return 0;
    if (path == INTERPRET)
        *checksum = (*checksum ^ cpu.x[0]) * UINT64_C(1099511628211) + cpu.x[2];
    *ns = (double)(end - start);
    return 1;
}

static double median(double v[SAMPLES]) {
    for (size_t i = 1; i < SAMPLES; ++i) {
        double value = v[i];
        size_t j = i;
        while (j && v[j - 1] > value) {
            v[j] = v[j - 1];
            --j;
        }
        v[j] = value;
    }
    return v[SAMPLES / 2];
}

static int run(program *p, const workload *w, mp_native *native, result *r) {
    r->native_covered = native != NULL;
    for (unsigned trial = 0; trial <= SAMPLES; ++trial) {
        prepare(p, w, trial);
        unsigned paths = r->native_covered ? PATHS : NATIVE;
        for (unsigned j = 0; j < paths; ++j) {
            enum path path = (enum path)((trial + j) % paths);
            double elapsed;
            int ok = sample(p, w, path, native, &elapsed, &r->checksum);
            if (ok < 0) {
                fprintf(stderr, "jitbench: %s trial=%u path=%d failed parity, coverage or clock\n",
                        w->name, trial, path);
                return 0;
            }
            if (!ok) r->native_covered = 0;
            else if (trial) r->ns[path][trial - 1] = elapsed;
        }
        if (trial) {
            unsigned i = trial - 1;
            r->observer_delta[i] = (r->ns[OBSERVE][i] / r->ns[INTERPRET][i] - 1) * 100;
        }
    }
    return 1;
}

static void report(const workload *w, result *r, const char *off) {
    unsigned blocks = STEPS / w->stride;
    printf("jitbench: case=%s instructions=%u samples=%u checksum=%016" PRIx64
           " interpreter_median_ns=%.0f observer_blocks=%u observer_median_ns=%.0f"
           " observer_paired_delta_pct=%+.2f",
           w->name, STEPS + 1u, (unsigned)SAMPLES, r->checksum,
           median(r->ns[INTERPRET]), blocks, median(r->ns[OBSERVE]), median(r->observer_delta));
    if (r->native_covered)
        printf(" jit=on native_blocks=%u native_instructions=%u native_median_ns=%.0f\n",
               blocks, STEPS - blocks, median(r->ns[NATIVE]));
    else
        printf(" jit=off (%s)\n", off);
}

int main(int argc, char **argv) {
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--portable"))) return 2;
    static program p;
    enum { COUNT = sizeof cases / sizeof cases[0] };
    result results[COUNT] = {0};
    mp_native *native = argc == 1 ? mp_native_create() : NULL;
    const char *off = native ? "incomplete native coverage" :
                      argc == 2 ? "portable only" : mp_native_unavailable_reason();
    for (size_t i = 0; i < COUNT; ++i) {
        if (!run(&p, &cases[i], native, &results[i])) {
            if (native) mp_native_destroy(native);
            return 1;
        }
    }
    if (native) mp_native_destroy(native);
    /* Never publish partial timing results after a failed comparison. */
    for (size_t i = 0; i < COUNT; ++i) report(&cases[i], &results[i], off);
    return 0;
}
