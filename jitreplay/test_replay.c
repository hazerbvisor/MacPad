#include "mp_replay_table.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "jitreplay line %d: %s\n", __LINE__, #expr); \
    return 1; \
} } while (0)

/* Exercise the real generated C table even on hosts that cannot link ARM64.
 * The ARM64 build replaces these two test doubles with generated assembly. */
#ifdef MP_REPLAY_TEST_DOUBLES
void mp_replay_leaf_0(mp_cpu *cpu) { cpu->x[0] += 1; cpu->sp -= 16; }
void mp_replay_leaf_1(mp_cpu *cpu) { cpu->x[0] = 65; }
#endif

int main(void)
{
    const uint8_t exact[] = {0x00,0x04,0x00,0x91, 0xff,0x43,0x00,0xd1};
    const uint8_t changed[] = {0x00,0x04,0x00,0x91, 0xff,0x43,0x00,0x91};
    const uint8_t mov[] = {0x20,0x08,0x80,0x52};
    const uint8_t extra[] = {0x20,0x08,0x80,0x52, 0x1f,0x20,0x03,0xd5};
    mp_replay_stats stats = {0};
    mp_cpu_backend dispatch = mp_replay_backend;
    mp_cpu cpu;
    memset(&cpu, 0, sizeof cpu);
    cpu.pc = 0x1000;
    cpu.sp = 0x2000;
    cpu.x[0] = 4;
    cpu.nzcv = 0x60000000u;
    cpu.tpidr_el0 = 99;

    CHECK(mp_replay_count == 2);
    CHECK(dispatch(&stats, &cpu, exact, sizeof exact) == 1);
    CHECK(cpu.x[0] == 5 && cpu.sp == 0x1ff0 && cpu.pc == 0x1000);
    CHECK(dispatch(&stats, &cpu, mov, sizeof mov) == 1);
    CHECK(cpu.x[0] == 65 && cpu.sp == 0x1ff0 && cpu.pc == 0x1000);
    CHECK(cpu.nzcv == 0x60000000u && cpu.tpidr_el0 == 99);
    CHECK(stats.accepted == 2 && !stats.declined);

    mp_cpu saved;
    memcpy(&saved, &cpu, sizeof cpu);
    CHECK(!dispatch(&stats, &cpu, changed, sizeof changed));
    CHECK(!dispatch(&stats, &cpu, exact, 4)); /* Exact prefix, short key. */
    CHECK(!dispatch(&stats, &cpu, extra, sizeof extra)); /* Matching prefix, long key. */
    CHECK(!dispatch(&stats, &cpu, mov, 0));
    CHECK(!dispatch(&stats, &cpu, mov, 3));
    CHECK(!dispatch(&stats, &cpu, mov, SIZE_MAX));
    CHECK(!dispatch(&stats, &cpu, NULL, sizeof mov));
    CHECK(!dispatch(&stats, NULL, mov, sizeof mov));
    CHECK(!dispatch(NULL, &cpu, mov, sizeof mov));
    CHECK(stats.accepted == 2 && stats.declined == 8);
    CHECK(memcmp(&saved, &cpu, sizeof cpu) == 0);

    /* A declined block must execute once, via the interpreter. */
    CHECK(mp_cpu_run_with_backend(&cpu, changed, sizeof changed, cpu.pc, 2,
                                  dispatch, &stats) == MP_CPU_LIMIT);
    CHECK(cpu.x[0] == 66 && cpu.sp == 0x2000 && cpu.pc == 0x1008);
    CHECK(stats.declined == 9 && stats.accepted == 2);
    CHECK(mp_cpu_run_with_backend(&cpu, exact, sizeof exact, cpu.pc, 2,
                                  dispatch, &stats) == MP_CPU_LIMIT);
    CHECK(cpu.x[0] == 67 && cpu.sp == 0x1ff0 && cpu.pc == 0x1010);
    CHECK(stats.accepted == 3 && stats.declined == 9);
    stats.accepted = stats.declined = SIZE_MAX;
    CHECK(dispatch(&stats, &cpu, mov, sizeof mov) == 1);
    CHECK(!dispatch(&stats, &cpu, changed, sizeof changed));
    CHECK(stats.accepted == SIZE_MAX && stats.declined == SIZE_MAX);
#ifdef MP_REPLAY_TEST_DOUBLES
    puts("jitreplay: exact dispatch and fallback passed with C test doubles (not ARM64)");
#else
    puts("jitreplay: exact dispatch and fallback passed with statically linked ARM64 leaves");
#endif
    return 0;
}
