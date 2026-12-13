/* Interpret the isolated __text of our own guest workload. The SVC is
   decoded by the clock service, never entered as a host instruction. */
#include "../clockpage/mp_clockpage.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEXT UINT64_C(0x100000200)

typedef struct {
    uint8_t text[256];
    size_t size;
    unsigned reads;
    mp_clockpage_t clock;
} machine;

static int fetch(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    machine *m = ctx;
    if (length != 4 || address < TEXT || address - TEXT > m->size - 4) return 0;
    memcpy(bytes, m->text + (address - TEXT), length);
    return 1;
}

static int sample(void *ctx, uint64_t address, uint8_t *bytes, size_t length)
{
    machine *m = ctx;
    ++m->reads;
    assert(address == MP_CLOCKPAGE_BASE + 0x98 && length == 8);
    return mp_clockpage_read(&m->clock, address, bytes, length);
}

static void check(machine m, uint64_t delta)
{
    mp_cpu c = {.pc = TEXT, .sp = 0x2000, .nzcv = 0xb0000000u};
    const uint64_t initial = UINT64_C(0x12345678fffffff0);
    assert(mp_clockpage_update(&m.clock, initial, 16));
    unsigned traps = 0, compares = 0;
    for (unsigned step = 0; step < 64; ++step) {
        const uint64_t pc = c.pc;
        mp_cpu_stop stop = mp_cpu_run_mapped(&c, 1, fetch, sample, NULL, &m);
        if (stop == MP_CPU_EXIT) {
            assert(traps == 1 + (delta != 0) && compares == traps && m.reads == 2 * traps);
            assert(c.x[0] == initial + 16 + (delta ? delta + 17 : 0));
            assert(c.sp == 0x2000 && !c.x[30]);
            return;
        }
        if (stop == MP_CPU_SVC) {
            mp_darwin_trap t;
            assert(++traps <= 2 && m.reads == 2 * traps - 1);
            assert(mp_clockpage_handle(&m.clock, &c, stop, fetch, &m, &t) == MP_DARWIN_RESUME);
            assert(t.pc == pc && t.number == -3 && c.x[0] == m.clock.absolute);
            /* A change confined to the high half must force a second call. */
            if (traps == 1) assert(mp_clockpage_update(&m.clock, initial + 17, 16 + delta));
            continue;
        }
        if (stop != MP_CPU_LIMIT)
            fprintf(stderr, "clock retry: stop %d at guest +0x%llx\n", stop,
                    (unsigned long long)(pc - TEXT));
        assert(stop == MP_CPU_LIMIT);
        const uint8_t *p = m.text + (pc - TEXT);
        const uint32_t w = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        if ((w & 0xffe0fc1fu) == 0xeb00001fu) { /* CMP Xn,Xm */
            ++compares;
            assert(!!(c.nzcv & 0x40000000u) == (!delta || compares == 2));
        }
    }
    assert(0 && "clock retry exceeded guest budget");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    machine m = {0};
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    m.size = fread(m.text, 1, sizeof m.text, f);
    assert(m.size && !(m.size & 3) && feof(f) && !ferror(f));
    fclose(f);
    check(m, 0);
    check(m, 9);
    check(m, UINT64_C(1) << 32);
    puts("CPU: compiled guest clock retry passed for stable, low-word and high-word changes");
    return 0;
}
