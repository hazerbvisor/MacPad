#include "../../../cpu/mp_cpu.h"
#include <stdio.h>
#include <string.h>
#include "fixture_word.h"

typedef struct {
    uint64_t pc;
    unsigned fetches;
} test_fetch;

static int fetch(void *opaque, uint64_t pc, uint8_t *bytes, size_t size) {
    test_fetch *test = opaque;
    if (++test->fetches != 1 || pc != test->pc || size != sizeof entry_word)
        return 0;
    memcpy(bytes, entry_word, size);
    return 1;
}

int main(void) {
    const uint64_t slides[] = {UINT64_C(0x140000000), UINT64_C(0x440008000)};
    for (size_t i=0; i<sizeof slides/sizeof *slides; ++i) {
        test_fetch t = {.pc=slides[i]+ENTRY_OFFSET};
        mp_cpu cpu = {.pc=t.pc, .sp=UINT64_C(0x7fff8010),
                      .nzcv=UINT32_C(0x90000000), .tpidr_el0=UINT64_C(0x28000)};
        for (unsigned j=0; j<31; ++j) cpu.x[j] = UINT64_C(0xdead000000000000)+j;
        const mp_cpu before = cpu;
        if (mp_cpu_run_mapped(&cpu, 1, fetch, NULL, NULL, &t) != MP_CPU_LIMIT ||
            t.fetches != 1 || cpu.pc != t.pc+4 || cpu.x[0] != 42 ||
            cpu.sp != before.sp || cpu.nzcv != before.nzcv || cpu.tpidr_el0 != before.tpidr_el0 ||
            memcmp(cpu.x+1, before.x+1, sizeof cpu.x-sizeof cpu.x[0])) {
            fputs("pinned fixture: first instruction did not retire exactly once\n", stderr);
            return 1;
        }
    }
    puts("PASS: original fixture identity verified; MOV W0,#42 retired alone at two guest slides");
    return 0;
}
