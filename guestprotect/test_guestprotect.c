#include "mp_guestprotect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LIMIT = 512, CAP = 4*1024*1024 };
enum scenario {
    GOOD, WRONG_STOP, WRONG_PC, SELECTOR, ALIAS, PERMS, HIGH_PERMS, WRONG_SEGMENT,
    PARTIAL, ZERO_SIZE, OVERSIZE, WRAP, UNALIGNED, PREPATCH, TAMPER,
    MISS_FIRST, MISS_SECOND, MISS_BOTH, HOST_FIXUPS, BAD_VALUE, SHORT_WRITE, DUPLICATE
};

static uint64_t get(const uint8_t *p, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= (uint64_t)p[i] << (8*i);
    return v;
}
static void put(uint8_t *p, size_t n, uint64_t v) {
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8*i));
}
static int has(mp_image *im, uint64_t addr, uint64_t value) {
    uint8_t b[8];
    return mp_image_read(im, addr, b, 8) && get(b, 8) == value;
}
static mp_cpu_stop run(mp_guestprotect *t) {
    return mp_cpu_run_mapped(t->cpu, LIMIT, mp_guestprotect_fetch, mp_guestprotect_read,
                             mp_guestprotect_write, t);
}

/* Input is a writable copy of our own generated probe. Change only the
 * indicated STR before opening, never an instruction in a live mapping. */
static int probe(uint8_t *file, size_t n, uint64_t slide, enum scenario mode, size_t pcs[2]) {
    mp_image im = {0};
    mp_cpu cpu = {0};
    mp_guestprotect t;
    mp_darwin_trap trap = {0};
    uint8_t b[8] = {0};
    int ok = 0;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "protect: test %d line %d\n", \
    (int)mode, __LINE__); goto done; } } while (0)
    if (mode >= MISS_FIRST) {
        CHECK(n >= 4 && pcs[0] <= n-4 && pcs[1] <= n-4 &&
              get(file+pcs[0], 4) == 0xf9000022 && get(file+pcs[1], 4) == 0xf9000064);
        if (mode == MISS_FIRST || mode == MISS_BOTH || mode == HOST_FIXUPS) put(file+pcs[0], 4, 0xd503201f); /* NOP */
        if (mode == MISS_SECOND || mode == MISS_BOTH || mode == HOST_FIXUPS) put(file+pcs[1], 4, 0xd503201f);
        if (mode == BAD_VALUE) put(file+pcs[0], 4, 0xf9000024); /* str x4, [x1] */
        if (mode == SHORT_WRITE) put(file+pcs[0], 4, 0xb9000022); /* str w2, [x1] */
        if (mode == DUPLICATE) put(file+pcs[1], 4, 0xf9000022); /* str x2, [x1] */
    }
    CHECK(mp_image_open_bootstrap(&im, file, n, slide));
    cpu.pc = im.entry;
    cpu.sp = UINT64_C(0x700002000);
    const mp_image_segment *seg = &im.segments[1];
    CHECK(im.base == slide && im.const_addr == im.base+seg->fileoff &&
          (im.const_size == 40 || im.const_size == 56) && im.data_size == 16);
    const uint64_t a = im.const_addr+(im.const_size == 40 ? 8 : 16);
    const uint64_t z = im.const_addr+(im.const_size == 40 ? 24 : 40);
    const uint64_t x = im.data_addr;
    const uint64_t y = x+8;
    const uint64_t raw0 = get(file+(a-im.base), 8), raw1 = get(file+(z-im.base), 8);
    if (mode == PREPATCH) {
        put(b, 8, x);
        CHECK(mp_image_write(&im, a, b, 8) && !mp_guestprotect_init(&t, &im, &cpu) &&
              !t.image && !im.sealed);
        ok = 1;
        goto done;
    }
    CHECK(mp_guestprotect_init(&t, &im, &cpu) && t.expected.count == 2);
    CHECK(!mp_guestprotect_write(&t, a-1, b, 8) && !mp_guestprotect_write(&t, a+4, b, 4) &&
          !mp_guestprotect_write(&t, im.const_addr, b, 8) &&
          !mp_guestprotect_write(&t, UINT64_MAX, b, 8) && has(&im, a, raw0));
    mp_cpu_stop stop = run(&t);
    if (mode == BAD_VALUE || mode == SHORT_WRITE || mode == DUPLICATE) {
        const int second = mode == DUPLICATE;
        CHECK(stop == MP_CPU_FAULT && cpu.pc == im.base+pcs[second] &&
              !im.sealed && !t.seal_pc && !t.store_pc[1] &&
              has(&im, a, second ? x : raw0) && has(&im, z, raw1));
        ok = 1;
        goto done;
    }
    CHECK(stop == MP_CPU_SVC && cpu.x[16] == 74 && cpu.x[0] == seg->vmaddr &&
          cpu.x[1] == seg->vmsize && cpu.x[2] == 1 && (cpu.nzcv & 0x20000000) &&
          !im.sealed && !t.seal_pc && seg->initprot == 3 && seg->maxprot == 3);
    const int first = mode != MISS_FIRST && mode != MISS_BOTH && mode != HOST_FIXUPS;
    const int second = mode != MISS_SECOND && mode != MISS_BOTH && mode != HOST_FIXUPS;
    CHECK(!!t.store_pc[0] == first && !!t.store_pc[1] == second &&
          has(&im, a, first ? x : raw0) && has(&im, z, second ? y : raw1));
    switch (mode) {
    case WRONG_STOP: stop = MP_CPU_LIMIT; break;
    case WRONG_PC: cpu.pc -= 4; break;
    case SELECTOR: cpu.x[16] = 75; break;
    case ALIAS: cpu.x[16] |= UINT64_C(1)<<32; break;
    case PERMS: cpu.x[2] = 3; break;
    case HIGH_PERMS: cpu.x[2] |= UINT64_C(1)<<32; break;
    case WRONG_SEGMENT: cpu.x[0] = im.data_addr; break;
    case PARTIAL: cpu.x[1] = im.const_size; break;
    case ZERO_SIZE: cpu.x[1] = 0; break;
    case OVERSIZE: cpu.x[1] *= 2; break;
    case WRAP: cpu.x[1] = UINT64_MAX; break;
    case UNALIGNED: ++cpu.x[0]; break;
    case HOST_FIXUPS: /* Neither STR ran. Host-written words must not count. */
        put(b, 8, x);
        CHECK(mp_image_write(&im, a, b, 8));
        put(b, 8, y);
        CHECK(mp_image_write(&im, z, b, 8));
        break;
    case TAMPER: CHECK(mp_image_write(&im, z, b, 8)); break;
    default: break;
    }
    mp_cpu original;
    memcpy(&original, &cpu, sizeof cpu);
    const mp_darwin_result r = mp_guestprotect_handle(&t, stop, &trap);
    if (mode != GOOD) {
        const int invalid = mode == WRONG_STOP || mode == WRONG_PC;
        CHECK(r == (invalid ? MP_DARWIN_INVALID : MP_DARWIN_UNSUPPORTED) &&
              trap.pc == (invalid ? 0 : original.pc-4) &&
              !memcmp(&original, &cpu, sizeof cpu) && !im.sealed && !t.seal_pc &&
              seg->initprot == 3 && seg->maxprot == 3 &&
              has(&im, a, (first || mode == HOST_FIXUPS) ? x : raw0) &&
              has(&im, z, mode == TAMPER ? 0 : (second || mode == HOST_FIXUPS) ? y : raw1));
        ok = 1;
        goto done;
    }
    CHECK(r == MP_DARWIN_RESUME && trap.pc == original.pc-4 && t.seal_pc == trap.pc &&
          im.sealed && seg->initprot == 1 && seg->maxprot == 1);
    original.x[0] = original.x[1] = 0;
    original.nzcv &= ~UINT32_C(0x20000000);
    CHECK(!memcmp(&original, &cpu, sizeof cpu) &&
          mp_guestprotect_handle(&t, stop, &trap) == MP_DARWIN_INVALID);
    CHECK(t.store_pc[0] >= im.entry && t.store_pc[1] == t.store_pc[0]+4 &&
          t.store_pc[1] < trap.pc);
    pcs[0] = (size_t)(t.store_pc[0]-im.base);
    pcs[1] = (size_t)(t.store_pc[1]-im.base);
    CHECK(run(&t) == MP_CPU_FAULT && cpu.x[0] == 42 && cpu.x[1] == a &&
          cpu.pc > trap.pc && mp_image_fetch(&im, cpu.pc, b, 4) && get(b, 4) == 0xf900003f &&
          has(&im, a, x) && has(&im, z, y));
    CHECK(!mp_guestprotect_write(&t, z, b, 8) && !mp_guestprotect_write(&t, im.entry, b, 4) &&
          !mp_guestprotect_fetch(&t, a, b, 4) && mp_guestprotect_write(&t, x, b, 8) &&
          has(&im, x, get(b, 8)) && has(&im, z, y) &&
          !memcmp(im.segments[0].bytes, file, (size_t)im.segments[0].filesize) &&
          get(file+(a-im.base), 8) == raw0 && get(file+(z-im.base), 8) == raw1);
    printf("guest mprotect: base=%#llx stores=+%#zx,+%#zx svc=+%#llx range=%#llx+%#llx read-only denied-str=+%#llx\n",
           (unsigned long long)im.base, pcs[0], pcs[1], (unsigned long long)(trap.pc-im.base),
           (unsigned long long)seg->vmaddr, (unsigned long long)seg->vmsize,
           (unsigned long long)(cpu.pc-im.base));
    ok = 1;
done:
    mp_image_close(&im);
    return ok;
#undef CHECK
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    for (int i=1; i<3; ++i) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) return 1;
        uint8_t *file = malloc(CAP+1u);
        uint8_t *copy = malloc(CAP+1u);
        const size_t n = file && copy ? fread(file, 1, CAP+1u, f) : 0;
        int ok = n && n<=CAP && !ferror(f) && feof(f);
        fclose(f);
        size_t pcs[2] = {0};
        if (ok) ok = probe(file, n, UINT64_C(0x310000000), GOOD, pcs);
        for (int j=GOOD; ok && j<=DUPLICATE; ++j) {
            memcpy(copy, file, n);
            ok = probe(copy, n, UINT64_C(0x431238000), (enum scenario)j, pcs);
        }
        free(file);
        free(copy);
        if (!ok) return 1;
    }
    puts("PASS: guest requested a one-way seal, kept reading, faulted on rewrite; invalid calls and incomplete fixups rejected");
    return 0;
}
