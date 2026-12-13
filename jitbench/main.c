#define _POSIX_C_SOURCE 200809L
#include "mp_cpu.h"
#include "mp_native.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Fixed self-authored loop. CBNZ and RET are always interpreted. */
enum {
    PAIRS = 15, ITERATIONS = 4096, SAMPLES = 7,
    ARITHMETIC = PAIRS * 2 + 1, BLOCK = ARITHMETIC + 1,
    INSTRUCTIONS = BLOCK * ITERATIONS + 1, BASE = 0x10000
};

typedef struct {
    uint8_t code[(BLOCK + 1) * 4];
    size_t fetched;
} program;

typedef struct {
    mp_native *native;
    size_t accepted;
} counter;

static void emit(program *p, size_t i, uint32_t word) {
    for (unsigned b = 0; b < 4; ++b)
        p->code[4 * i + b] = (uint8_t)(word >> (b * 8));
}

static int fetch(void *context, uint64_t address, uint8_t *bytes, size_t size) {
    program *p = context;
    if (address < BASE || address - BASE > sizeof p->code - 4 || size != 4)
        return 0;
    memcpy(bytes, p->code + (size_t)(address - BASE), 4);
    ++p->fetched;
    return 1;
}

static int counted(void *context, mp_cpu *cpu, const uint8_t *text, size_t size) {
    counter *c = context;
    if (mp_native_backend(c->native, cpu, text, size) != 1) return 0;
    c->accepted += size / 4;
    return 1;
}

static int now(uint64_t *ns) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
    *ns = (uint64_t)t.tv_sec * UINT64_C(1000000000) + (uint64_t)t.tv_nsec;
    return 1;
}

/* 1 = verified, 0 = incomplete acceleration, -1 = invalid result or timing. */
static int sample(program *p, mp_native *native, uint64_t *elapsed) {
    mp_cpu cpu = {.pc = BASE, .sp = 0x8000};
    cpu.x[1] = ITERATIONS;
    counter c = {.native = native};
    p->fetched = 0;
    const uint64_t before = mp_native_run_count(native);
    uint64_t start, end;
    if (!now(&start)) return -1;
    mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(
        &cpu, INSTRUCTIONS, fetch, NULL, NULL, p, native ? counted : NULL, &c);
    if (!now(&end) || end <= start || stop != MP_CPU_EXIT ||
        p->fetched != INSTRUCTIONS || cpu.pc != BASE + 4 * BLOCK ||
        cpu.sp != 0x8000 || cpu.nzcv != 0 || cpu.tpidr_el0 != 0)
        return -1;
    const uint64_t k = PAIRS * ITERATIONS;
    if (cpu.x[0] != 3 * k || cpu.x[1] || cpu.x[2] != 3 * k * (k + 1) / 2)
        return -1;
    for (size_t i = 3; i < 31; ++i)
        if (cpu.x[i]) return -1;
    *elapsed = end - start;
    if (!native) return 1;
    const uint64_t after = mp_native_run_count(native);
    return after >= before && after - before == ITERATIONS &&
           c.accepted == ARITHMETIC * ITERATIONS;
}

static uint64_t median(uint64_t times[SAMPLES]) {
    for (size_t i = 1; i < SAMPLES; ++i) {
        uint64_t v = times[i];
        size_t j = i;
        while (j && times[j - 1] > v) {
            times[j] = times[j - 1];
            --j;
        }
        times[j] = v;
    }
    return times[SAMPLES / 2];
}

static int run(program *p, mp_native *native) {
    uint64_t samples[2][SAMPLES] = {{0}};
    int active = native != NULL;
    for (int i = 0; i <= SAMPLES; ++i) {
        for (int j = 0; j < 2; ++j) {
            int which = (i + j) % 2; /* Alternate execution order; i=0 warms up. */
            if (which && !active) continue;
            uint64_t ns;
            int ok = sample(p, which ? native : NULL, &ns);
            if (ok < 0) return 1;
            if (!ok) active = 0;
            else if (i) samples[which][i - 1] = ns;
        }
    }
    printf("jitbench: instructions=%d samples=%d interpreter_median_ns=%" PRIu64,
           INSTRUCTIONS, SAMPLES, median(samples[0]));
    if (active)
        printf(" jit=on native_instructions=%d native_median_ns=%" PRIu64 "\n",
               ARITHMETIC * ITERATIONS, median(samples[1]));
    else
        printf(" jit=off (%s)\n", native ? "incomplete native coverage" : "unavailable");
    return 0;
}

int main(void) {
    program p = {0};
    for (size_t i = 0; i < PAIRS; ++i) {
        emit(&p, 2 * i, 0x91000c00u);     /* ADD X0, X0, #3 */
        emit(&p, 2 * i + 1, 0x8b000042u); /* ADD X2, X2, X0 */
    }
    emit(&p, ARITHMETIC - 1, 0xd1000421u); /* SUB X1, X1, #1 */
    emit(&p, ARITHMETIC, 0xb5000001u | (((0u - ARITHMETIC) & 0x7ffffu) << 5));
    emit(&p, BLOCK, 0xd65f03c0u); /* RET */
    mp_native *native = mp_native_create();
    int result = run(&p, native);
    if (native) mp_native_destroy(native);
    if (result) fputs("jitbench: invalid execution or clock result\n", stderr);
    return result;
}
