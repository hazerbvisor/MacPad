/* Test adapter only. The scheduler, service handlers and checks are main.c's. */
#include "mp_cpu.h"
#include "mp_guestdata.h"
#include "mp_replay.h"

#include <stdio.h>
#include <string.h>

int mp_guestlaunch_main(void);
static size_t blocks, traps;
static int failed;
#ifdef MP_LAUNCH_REPLAY
static mp_replay_stats stats;
#else
static FILE *capture;
#endif

static int block(void *unused, mp_cpu *state, const uint8_t *text, size_t size) {
    (void)unused;
    ++blocks;
#ifdef MP_LAUNCH_REPLAY
    return mp_replay_backend(&stats, state, text, size);
#else
    (void)state;
    for (size_t i = 0; i < size; ++i)
        if (fprintf(capture, "%02x", (unsigned)text[i]) < 0) failed = 1;
    if (fputc('\n', capture) == EOF) failed = 1;
    return 0; /* Record the key; the interpreter still executes this block. */
#endif
}

/* The fixture passes an isolated, value-copyable guest mapping. Compare each
 * slice with a no-backend run, including stores and the PC after SVC. The real
 * service is invoked only once, after control returns to the scheduler. */
mp_cpu_stop mp_launch_run(mp_cpu *cpu, size_t budget, mp_cpu_access fetch,
                          mp_cpu_access read, mp_cpu_access write, void *context) {
    mp_cpu ref = *cpu;
    mp_guestdata_t shadow = *(mp_guestdata_t *)context;
    const mp_cpu_stop expected = mp_cpu_run_mapped(&ref, budget, fetch, read, write, &shadow);
    const mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(
        cpu, budget, fetch, read, write, context, block, NULL);
    if (stop == MP_CPU_SVC) ++traps;
    if (stop != expected || memcmp(cpu->x, ref.x, sizeof ref.x) ||
        cpu->pc != ref.pc || cpu->sp != ref.sp || cpu->nzcv != ref.nzcv ||
        cpu->tpidr_el0 != ref.tpidr_el0 ||
        memcmp(shadow.bytes, ((mp_guestdata_t *)context)->bytes, sizeof shadow.bytes)) {
        fprintf(stderr, "guest launch mismatch at reference PC 0x%llx\n",
                (unsigned long long)ref.pc);
        failed = 1;
        return MP_CPU_FAULT;
    }
    return stop;
}

int main(int argc, char **argv) {
#ifdef MP_LAUNCH_REPLAY
    (void)argv;
    if (argc != 1) return 2;
#else
    if (argc != 2 || !(capture = fopen(argv[1], "wbx"))) return 2;
#endif
    const int result = mp_guestlaunch_main();
#ifdef MP_LAUNCH_REPLAY
    if (stats.declined || stats.accepted != blocks) {
        fprintf(stderr, "guest launch replay incomplete: %zu accepted, %zu declined\n",
                stats.accepted, stats.declined);
        return 1;
    }
#else
    if (fclose(capture) != 0) failed = 1;
#endif
    if (failed || result || !blocks || !traps) return 1;
    printf("guest launch: %zu arithmetic calls, %zu SVC boundaries\n", blocks, traps);
    return 0;
}
