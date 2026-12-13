#include "mp_image.h"
#include "../cpu/mp_cpu.h"
#include "../jitcache/mp_jitcache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); \
} } while (0)

static void put32(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8));
}

static void put64(uint8_t *p, uint64_t value) {
    put32(p, (uint32_t)value);
    put32(p + 4, (uint32_t)(value >> 32));
}

static void cmd(uint8_t *p, uint32_t id, uint32_t n) {
    put32(p, id);
    put32(p + 4, n);
}

static void seg(uint8_t *p, const char *name, uint32_t addr, uint32_t off, uint32_t prot) {
    cmd(p, 0x19, 72);
    memcpy(p + 8, name, strlen(name));
    put32(p + 24, addr);
    put32(p + 32, 4096);
    put32(p + 40, off);
    put32(p + 48, 8);
    put32(p + 56, prot);
    put32(p + 60, prot);
}

enum { TEXT = 32, DATA = TEXT + 152, RW = DATA + 72, LINK = RW + 72, DYLD = LINK + 72,
       ID = DYLD + 48, BUILD = ID + 32, END = BUILD + 24, SIZE = 12296 };

static void check_permissions(const mp_image *im) {
    for (size_t i = 0; i < im->segment_count; ++i) {
        const mp_image_segment *s = &im->segments[i];
        CHECK(!(s->initprot & ~s->maxprot));
        CHECK(!(s->maxprot & MP_IMAGE_W) || !(s->maxprot & MP_IMAGE_X));
        if (im->sealed && !strcmp(s->name, "__DATA_CONST"))
            CHECK(s->initprot == MP_IMAGE_R && s->maxprot == MP_IMAGE_R);
    }
}

/* Observe the real dispatch/cache path, but execute only in the interpreter. */
static int observe(void *context, mp_cpu *cpu, const uint8_t *text, size_t n) {
    (void)cpu;
    const uint8_t *emitted;
    CHECK(n == 4 && mp_jitcache_get(context, 0, text, n, &emitted) && emitted);
    return 0;
}

static void run(mp_image *im, mp_jitcache_t *cache, uint64_t pc,
                mp_cpu_stop stop, uint64_t result) {
    mp_cpu cpu = {.pc = pc};
    CHECK(mp_cpu_run_mapped_with_backend(&cpu, 2, mp_image_fetch, mp_image_read,
                                         mp_image_write, im, observe, cache) == stop);
    CHECK(cpu.x[0] == result && cpu.pc == pc + (stop == MP_CPU_EXIT ? 4u : 0u));
}

static void cache_lifetime(uint8_t *f, uint64_t base) {
    mp_jitcache_t cache;
    mp_jitcache_init(&cache);
    const uint64_t epoch = cache.epoch, pc = base + END;
    uint8_t buf[8], values[8];
    mp_image im;
    CHECK(mp_image_open(&im, f, SIZE, base));
    run(&im, &cache, pc, MP_CPU_FAULT, 0);
    CHECK(!cache.misses && !cache.hits);
    mp_image_seal(&im);
    run(&im, &cache, pc, MP_CPU_EXIT, 1);
    memset(values, 0x4c, sizeof values);
    CHECK(mp_image_write(&im, base + 8192, values, sizeof values));
    CHECK(mp_image_read(&im, base + 8192, buf, sizeof buf) && !memcmp(buf, values, 8));
    CHECK(!mp_image_write(&im, pc, values, sizeof values));
    CHECK(!mp_image_write(&im, base + 4096, values, sizeof values));
    CHECK(mp_image_fetch(&im, pc, buf, sizeof buf) && !memcmp(buf, f + END, 8));
    run(&im, &cache, pc, MP_CPU_EXIT, 1);
    CHECK(cache.hits == 1 && cache.misses == 1 && cache.epoch == epoch);

    /* Replacement is an address-space decision, not an ordinary data store. */
    mp_jitcache_invalidate(&cache);
    mp_image_close(&im);
    run(&im, &cache, pc, MP_CPU_FAULT, 0);
    CHECK(cache.epoch != epoch && cache.invalidations == 1);
    put32(f + END, 0x91000800u); /* Same VA, now add x0, x0, #2. */
    CHECK(mp_image_open(&im, f, SIZE, base));
    CHECK(!im.sealed && mp_image_read(&im, base + 8192, buf, 8) && !buf[0]);
    run(&im, &cache, pc, MP_CPU_FAULT, 0);
    mp_image_seal(&im);
    run(&im, &cache, pc, MP_CPU_EXIT, 2);
    CHECK(cache.hits == 1 && cache.misses == 2);
    mp_jitcache_invalidate(&cache);
    mp_image_close(&im);
    puts("image: sealed code, data-store cache reuse and same-address replacement passed");
}

/* Build metadata only: no chain or trie is decoded here. Give the tiny
 * fixture a second __TEXT section, two u32 initializers and two adjacent
 * nonoverlapping link-edit spans. Leave room for a mixed-command negative. */
static void modern_metadata(const uint8_t *classic, uint64_t base) {
    enum { SEC = TEXT + 72, INIT = SEC + 80, FIX = DYLD + 80, EXP = FIX + 16,
           AUX = EXP + 16, HDR = END + 80, CODE = 1024, TABLE = CODE + 8,
           META = 12288, TOTAL = META + 64 };
    uint8_t f[TOTAL] = {0};
    memcpy(f, classic, INIT);
    memcpy(f + INIT + 80, classic + INIT, END - INIT);
    put32(f + 16, 9);
    put32(f + 20, HDR - 32);
    put32(f + TEXT + 4, 232);
    put32(f + TEXT + 64, 2);
    put32(f + SEC + 32, CODE);
    put32(f + SEC + 48, CODE);
    memcpy(f + CODE, classic + END, 8);
    memcpy(f + INIT, "__init_offsets", 14);
    memcpy(f + INIT + 16, "__TEXT", 6);
    put32(f + INIT + 32, TABLE);
    put32(f + INIT + 40, 8);
    put32(f + INIT + 48, TABLE);
    put32(f + INIT + 52, 2);
    put32(f + INIT + 64, 0x16);
    put32(f + TABLE, CODE);
    put32(f + TABLE + 4, CODE + 4);
    put32(f + LINK + 80 + 48, 64);
    cmd(f + FIX, 0x80000034u, 16);
    put32(f + FIX + 8, META);
    put32(f + FIX + 12, 32);
    cmd(f + EXP, 0x80000033u, 16);
    put32(f + EXP + 8, META + 32);
    put32(f + EXP + 12, 8);
    cmd(f + AUX, 0x26, 16);
    put32(f + AUX + 8, META + 40);
    put32(f + AUX + 12, 8);

    mp_image im;
    uint8_t buf[8];
    CHECK(mp_image_open(&im, f, TOTAL, base));
    CHECK(!im.linked && !im.sealed && !im.rebase.size && !im.bind.size &&
          im.chained.offset == META && im.chained.size == 32 &&
          im.exports.offset == META + 32 && im.exports.size == 8);
    CHECK(im.init_is_offset && im.init_count == 2 && im.init_addr == base + TABLE);
    CHECK(mp_image_read(&im, im.init_addr, buf, 8) && !memcmp(buf, f + TABLE, 8));
    CHECK(!mp_image_write(&im, im.init_addr, buf, 4));
    mp_image_seal(&im);
    CHECK(!mp_image_fetch(&im, im.init_addr, buf, 4));
    CHECK(mp_image_fetch(&im, base + CODE, buf, 8) && !memcmp(buf, f + CODE, 8));
    mp_image_close(&im);

    const struct { size_t off; uint32_t value; } invalid[] = {
        {FIX, 0x26}, {EXP, 0x26}, {AUX, 0x80000033u}, {AUX, 0x80000034u},
        {FIX + 4, 8}, {EXP + 4, 24}, {FIX + 8, 4096}, {EXP + 8, 8192},
        {FIX + 12, 27}, {EXP + 12, 1}, {EXP + 8, META + 31},
        {FIX + 12, UINT32_MAX}, {EXP + 8, UINT32_MAX}, {EXP + 8, TOTAL - 7},
        {INIT, 0}, {INIT + 64, 0}, {INIT + 40, 0}, {INIT + 40, 5}, {INIT + 40, 260},
        {TABLE, 0}, {TABLE, CODE + 1}, {TABLE + 4, TABLE}, {TABLE + 4, UINT32_MAX}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *p = f + invalid[i].off, old[4];
        memcpy(old, p, 4);
        put32(p, invalid[i].value);
        CHECK(!mp_image_open(&im, f, TOTAL, base));
        CHECK(!im.file && !im.segment_count && !im.chained.size && !im.init_count);
        memcpy(p, old, 4);
    }
    /* Classic bind metadata cannot coexist with the modern pair in either
     * order. Use a distinct, in-range payload to isolate the format gate. */
    put32(f + 16, 10);
    put32(f + 20, HDR + 48 - 32);
    cmd(f + HDR, 0x80000022u, 48);
    put32(f + HDR + 16, META + 48);
    put32(f + HDR + 20, 8);
    CHECK(!mp_image_open(&im, f, TOTAL, base));
    memcpy(f + HDR, f + FIX, 48);
    memset(f + FIX, 0, 48);
    cmd(f + FIX, 0x22, 48);
    put32(f + FIX + 16, META + 48);
    put32(f + FIX + 20, 8);
    CHECK(!mp_image_open(&im, f, TOTAL, base));
    puts("image: chained span provenance, offset initializer bounds and format conflicts passed");
}

/* Distinguish the raw PC from a file offset, the start of __text, and an
 * already-slid address. This tiny original probe returns 42 only if the
 * interpreter starts after the extra leading add. */
static void dylinker_unit(void) {
    enum { SEC = TEXT + 72, META = TEXT + 152, VER = META + 72, NAME = VER + 24,
           TH = NAME + 32, PC = TH + 272, LAST = TH + 288, CODE = 1024, TOTAL = 4104 };
    const uint64_t vm = UINT64_C(0x100000000), slide = UINT64_C(0x200000000);
    uint8_t raw[TOTAL + 1] = {0}, *f = raw + 1;
    put32(f, 0xfeedfacfu);
    put32(f + 4, 0x0100000c);
    put32(f + 12, MP_IMAGE_DYLINKER);
    put32(f + 16, 5);
    put32(f + 20, LAST - 32);
    put32(f + 24, 1);
    seg(f + TEXT, "__TEXT", 0, 0, 5);
    put32(f + TEXT + 4, 152);
    put64(f + TEXT + 24, vm);
    put32(f + TEXT + 48, 4096);
    put32(f + TEXT + 64, 1);
    memcpy(f + SEC, "__text", 6);
    memcpy(f + SEC + 16, "__TEXT", 6);
    put64(f + SEC + 32, vm + CODE);
    put32(f + SEC + 40, 12);
    put32(f + SEC + 48, CODE);
    put32(f + SEC + 52, 2);
    seg(f + META, "__LINKEDIT", 0, 4096, 1);
    put64(f + META + 24, vm + 4096);
    cmd(f + VER, 0x32, 24);
    put32(f + VER + 8, 1);
    put32(f + VER + 12, 11u << 16);
    cmd(f + NAME, 0x0f, 32);
    put32(f + NAME + 8, 12);
    memcpy(f + NAME + 12, "/usr/lib/dyld", 14);
    cmd(f + TH, 0x05, 288);
    put32(f + TH + 8, 6);
    put32(f + TH + 12, 68);
    put64(f + PC, vm + CODE + 4);
    put32(f + CODE, 0x91000400u); /* add x0, x0, #1 */
    put32(f + CODE + 4, 0x9100a800u); /* add x0, x0, #42 */
    put32(f + CODE + 8, 0xd65f03c0u); /* ret */

    mp_image im;
    CHECK(!mp_image_open_bootstrap(&im, f, TOTAL, slide));
    CHECK(mp_image_open(&im, f, TOTAL, slide));
    CHECK(im.base == vm + slide && im.entry == vm + slide + CODE + 4);
    CHECK(im.text_addr == im.entry - 4 && im.text_size == 12);
    CHECK(!strcmp(im.install_name, "/usr/lib/dyld") && !im.interpreter[0]);
    mp_cpu cpu = {.pc = im.entry};
    CHECK(mp_cpu_run_mapped(&cpu, 2, mp_image_fetch, mp_image_read,
                            mp_image_write, &im) == MP_CPU_FAULT);
    mp_image_seal(&im);
    CHECK(mp_cpu_run_mapped(&cpu, 2, mp_image_fetch, mp_image_read,
                            mp_image_write, &im) == MP_CPU_EXIT && cpu.x[0] == 42);
    mp_image_close(&im);

    for (size_t n = 0; n < TOTAL; ++n) CHECK(!mp_image_open(&im, f, n, slide));
    /* Every non-PC word must be zero, including SP, CPSR and reserved flags. */
    for (size_t off = TH + 16; off < LAST; off += 4) {
        if (off == PC || off == PC + 4) continue;
        put32(f + off, 1);
        CHECK(!mp_image_open(&im, f, TOTAL, slide));
        put32(f + off, 0);
    }
    const struct { size_t off; uint32_t value; } bad[] = {
        {12, MP_IMAGE_EXECUTE}, {12, MP_IMAGE_DYLIB}, {24, 0}, {24, UINT32_MAX},
        {NAME, 0x0e}, {NAME, 0x0d}, {NAME + 4, 24}, {NAME + 8, 8},
        {NAME + 12, 0}, {NAME + 24, UINT32_MAX}, {NAME + 28, 1},
        {TH, 0x04}, {TH, 0x80000028u}, {TH + 4, 280}, {TH + 8, 1},
        {TH + 12, 67}, {TH + 12, 69}, {PC, 0}, {PC, CODE + 1}, {PC, CODE - 4},
        {PC, CODE + 12}, {PC, 4096}, {PC + 4, 0}, {PC + 4, 3}, {PC + 4, UINT32_MAX}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        uint8_t *p = f + bad[i].off, old[4];
        memcpy(old, p, 4);
        put32(p, bad[i].value);
        CHECK(!mp_image_open(&im, f, TOTAL, slide));
        CHECK(!im.file && !im.entry && !im.segment_count && !im.install_name[0]);
        memcpy(p, old, 4);
    }
    put32(f + 16, 6);
    put32(f + 20, LAST + 288 - 32);
    memcpy(f + LAST, f + TH, 288);
    CHECK(!mp_image_open(&im, f, TOTAL, slide));
    put32(f + 20, LAST + 32 - 32);
    memcpy(f + LAST, f + NAME, 32);
    CHECK(!mp_image_open(&im, f, TOTAL, slide));
    put32(f + 20, LAST + 24 - 32);
    cmd(f + LAST, 0x80000028u, 24);
    put64(f + LAST + 8, CODE);
    put64(f + LAST + 16, 0);
    CHECK(!mp_image_open(&im, f, TOTAL, slide));
    puts("image: ARM64 UNIXTHREAD slid PC, state, command roles and truncations passed");
}

/* Exercise the opt-in bootstrap lifecycle with an original 5-word program.
 * Model a guest copying a slid data pointer into its const slot, updating
 * its private marker and reading it indirectly. No host fixup is applied. */
static void bootstrap_section(uint8_t *p, const char *segment, const char *name,
                              uint32_t start, uint32_t addr, uint32_t len, int text) {
    seg(p, segment, start, start, text ? 5u : 3u);
    put32(p + 4, 152);
    put32(p + 48, 4096);
    put32(p + 64, 1);
    p += 72;
    memcpy(p, name, strlen(name));
    memcpy(p + 16, segment, strlen(segment));
    put32(p + 32, addr);
    put32(p + 40, len);
    put32(p + 48, addr);
    put32(p + 52, text ? 2u : 3u);
    if (text) put32(p + 64, UINT32_C(0x80000400));
}

static void bootstrap_unit(void) {
    enum { CONST = TEXT + 152, PRIV = CONST + 152, META = PRIV + 152,
           VER = META + 72, NAME = VER + 24, TH = NAME + 32, UUID = TH + 288,
           FIX = UUID + 24, LAST = FIX + 16, CODE = 1024, SLOT = 4096,
           MARK = 8192, TABLE = 12288, TOTAL = TABLE + 80 };
    uint8_t raw[TOTAL + 1] = {0}, *f = raw + 1, buf[8], initial[8], updated[8];
    const uint64_t slide = UINT64_C(0x300000000);
    put32(f, 0xfeedfacfu);
    put32(f + 4, 0x0100000c);
    put32(f + 12, MP_IMAGE_DYLINKER);
    put32(f + 16, 9);
    put32(f + 20, LAST - 32);
    put32(f + 24, 1);
    bootstrap_section(f + TEXT, "__TEXT", "__text", 0, CODE, 20, 1);
    bootstrap_section(f + CONST, "__DATA_CONST", "__const", SLOT, SLOT, 8, 0);
    put32(f + CONST + 68, 0x10);
    bootstrap_section(f + PRIV, "__DATA", "__data", MARK, MARK, 4, 0);
    seg(f + META, "__LINKEDIT", TABLE, TABLE, 1);
    put32(f + META + 48, 80);
    cmd(f + VER, 0x32, 24);
    put32(f + VER + 8, 1);
    put32(f + VER + 12, 12u << 16);
    cmd(f + NAME, 0x0f, 32);
    put32(f + NAME + 8, 12);
    memcpy(f + NAME + 12, "/usr/lib/dyld", 14);
    cmd(f + TH, 0x05, 288);
    put32(f + TH + 8, 6);
    put32(f + TH + 12, 68);
    put32(f + TH + 272, CODE);
    cmd(f + UUID, 0x1b, 24);
    f[UUID + 8] = 37;
    cmd(f + FIX, 0x80000034u, 16);
    put32(f + FIX + 8, TABLE);
    put32(f + FIX + 12, 80);
    /* Original chained metadata: zero imports, one non-authenticated slot.
     * The mapper checks span provenance only, not the contents or target. */
    put32(f + TABLE + 4, 32);
    put32(f + TABLE + 8, 80);
    put32(f + TABLE + 12, 80);
    put32(f + TABLE + 20, 1);
    put32(f + TABLE + 32, 4);
    put32(f + TABLE + 40, 24);
    put32(f + TABLE + 56, 24);
    put32(f + TABLE + 60, (2u << 16) | 4096);
    put32(f + TABLE + 64, SLOT);
    put32(f + TABLE + 76, 1);
    put64(f + SLOT, MARK);
    put32(f + MARK, 7);
    put32(f + CODE,      0xf9000001u); /* str x1, [x0] */
    put32(f + CODE + 4,  0xb9000043u); /* str w3, [x2] */
    put32(f + CODE + 8,  0xf9400004u); /* ldr x4, [x0] */
    put32(f + CODE + 12, 0xb9400080u); /* ldr w0, [x4] */
    put32(f + CODE + 16, 0xd65f03c0u); /* ret */

    mp_image im, other;
    CHECK(!mp_image_open(&im, f, TOTAL, slide));
    CHECK(mp_image_open_bootstrap(&im, f, TOTAL, slide));
    CHECK(mp_image_open_bootstrap(&other, f, TOTAL, slide));
    CHECK(im.bootstrap && !im.sealed && !im.linked && im.segment_count == 4);
    CHECK(im.entry == slide + CODE && !memcmp(im.uuid, f + UUID + 8, sizeof im.uuid));
    CHECK(im.const_addr == slide + SLOT && im.const_size == 8);
    CHECK(im.data_addr == slide + MARK && im.data_size == 4);
    CHECK(im.chained.offset == TABLE && im.chained.size == 80 && !im.exports.size);
    put64(initial, MARK);
    put64(updated, slide + MARK);
    check_permissions(&im);
    CHECK(mp_image_fetch(&im, im.entry, buf, 4) && !memcmp(buf, f + CODE, 4));
    CHECK(!mp_image_write(&im, im.entry, updated, 8));
    CHECK(!mp_image_write(&im, im.base + TABLE, updated, 8));
    CHECK(!mp_image_write(&im, im.const_addr + 1, updated, 8));
    CHECK(!mp_image_write(&im, im.data_addr + 3, updated, 2));
    CHECK(!mp_image_write(&im, im.data_addr, updated, SIZE_MAX));
    CHECK(!mp_image_write(&im, UINT64_MAX, updated, 8));
    CHECK(!mp_image_fetch(&im, im.const_addr, buf, 4));
    CHECK(!mp_image_fetch(&im, im.data_addr, buf, 4));
    CHECK(!mp_image_fetch(&im, im.entry + 16, buf, 8));
    CHECK(mp_image_read(&im, im.const_addr, buf, 8) && !memcmp(buf, initial, 8));
    mp_cpu cpu = {.pc = im.entry, .x = {im.const_addr, im.data_addr, im.data_addr, 42}};
    CHECK(mp_cpu_run_mapped(&cpu, 5, mp_image_fetch, mp_image_read,
                            mp_image_write, &im) == MP_CPU_EXIT && cpu.x[0] == 42);
    CHECK(mp_image_read(&im, im.const_addr, buf, 8) && !memcmp(buf, updated, 8));
    CHECK(mp_image_read(&other, im.const_addr, buf, 8) && !memcmp(buf, initial, 8));
    CHECK(mp_image_read(&other, im.data_addr, buf, 4) && buf[0] == 7);
    CHECK(!memcmp(f + SLOT, initial, 8) && f[MARK] == 7);

    mp_image_seal(&im);
    mp_image_seal(&im);
    CHECK(im.sealed && !other.sealed);
    check_permissions(&im);
    CHECK(!mp_image_write(&im, im.const_addr, initial, 8));
    CHECK(!mp_image_fetch(&im, im.const_addr, buf, 4));
    cpu = (mp_cpu){.pc = im.entry, .x = {im.const_addr, 0, im.data_addr, 53}};
    CHECK(mp_cpu_run_mapped(&cpu, 5, mp_image_fetch, mp_image_read,
                            mp_image_write, &im) == MP_CPU_FAULT && cpu.pc == im.entry);
    CHECK(mp_image_read(&im, im.const_addr, buf, 8) && !memcmp(buf, updated, 8));
    cpu.pc += 4; /* A fresh entry into only the marker update/read suffix. */
    CHECK(mp_cpu_run_mapped(&cpu, 4, mp_image_fetch, mp_image_read,
                            mp_image_write, &im) == MP_CPU_EXIT && cpu.x[0] == 53);
    CHECK(mp_image_write(&other, im.const_addr, updated, 8));
    CHECK(mp_image_read(&other, im.data_addr, buf, 4) && buf[0] == 7);
    mp_image_close(&other);
    mp_image_close(&im);
    CHECK(!im.bootstrap && !im.uuid[0] && !im.const_addr && !im.const_size);
    CHECK(!mp_image_fetch(&im, slide + CODE, buf, 4));

    for (size_t n = 0; n < TOTAL; ++n) CHECK(!mp_image_open_bootstrap(&im, f, n, slide));
    const struct { size_t off; uint32_t value; } bad[] = {
        {8, 0x80000002u}, {12, MP_IMAGE_DYLIB}, {12, MP_IMAGE_EXECUTE}, {24, 0},
        {CONST + 68, 0}, {PRIV + 68, 0x10}, {CONST + 68, 0x11}, {CONST + 64, 0},
        {CONST + 72, 0}, {CONST + 72 + 40, 7}, {CONST + 72 + 64, 1},
        {PRIV + 72 + 64, 9}, {PRIV + 72 + 68, 1}, {PRIV + 72 + 40, 0},
        {PRIV + 24, SLOT}, {CONST + 40, MARK}, {TH + 272, SLOT}, {TH + 272, MARK},
        {UUID + 8, 0}, {UUID, 0x80000028u}, {FIX, 0x80000033u}, {FIX + 8, SLOT},
        {FIX + 8, MARK}, {FIX + 8, TABLE + 1}, {FIX + 12, 27}, {FIX + 12, UINT32_MAX}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        uint8_t *p = f + bad[i].off, old[4];
        memcpy(old, p, 4);
        put32(p, bad[i].value);
        CHECK(!mp_image_open_bootstrap(&im, f, TOTAL, slide));
        CHECK(!im.file && !im.bootstrap && !im.const_size && !im.segment_count);
        memcpy(p, old, 4);
    }
    const size_t starts[] = {TEXT, CONST, PRIV, META};
    for (size_t i = 0; i < sizeof starts / sizeof *starts; ++i) {
        uint8_t *p = f + starts[i] + 56, old[8];
        memcpy(old, p, 8);
        put32(p, 7);
        put32(p + 4, 7);
        CHECK(!mp_image_open_bootstrap(&im, f, TOTAL, slide));
        memcpy(p, old, 8);
    }
    put32(f + 16, 10);
    put32(f + 20, LAST + 24 - 32);
    memcpy(f + LAST, f + UUID, 24);
    CHECK(!mp_image_open_bootstrap(&im, f, TOTAL, slide));
    put32(f + 20, LAST + 16 - 32);
    memcpy(f + LAST, f + FIX, 16);
    CHECK(!mp_image_open_bootstrap(&im, f, TOTAL, slide));
    puts("image: opt-in bootstrap pre-seal guest stores, one-way const seal and isolation passed");
}

/* The tiny metadata image deliberately leaves a large zero-fill tail. */
static void unit(void) {
    uint8_t raw[SIZE + 1] = {0}, *f = raw + 1;
    put32(f, 0xfeedfacfu);
    put32(f + 4, 0x0100000c);
    put32(f + 12, MP_IMAGE_DYLIB);
    put32(f + 16, 7);
    put32(f + 20, END - 32);
    seg(f + TEXT, "__TEXT", 0, 0, 5);
    put32(f + TEXT + 4, 152);
    put32(f + TEXT + 48, 4096);
    put32(f + TEXT + 64, 1);
    uint8_t *section = f + TEXT + 72;
    memcpy(section, "__text", 6);
    memcpy(section + 16, "__TEXT", 6);
    put32(section + 32, END);
    put32(section + 40, 8);
    put32(section + 48, END);
    put32(section + 52, 2);
    seg(f + DATA, "__DATA_CONST", 4096, 4096, 3);
    seg(f + RW, "__DATA", 8192, 8192, 3);
    seg(f + LINK, "__LINKEDIT", 12288, 12288, 1);
    cmd(f + DYLD, 0x80000022u, 48);
    put32(f + DYLD + 40, 12288);
    put32(f + DYLD + 44, 8);
    cmd(f + ID, 0x0d, 32);
    put32(f + ID + 8, 24);
    memcpy(f + ID + 24, "fixture", 7);
    cmd(f + BUILD, 0x32, 24);
    put32(f + BUILD + 8, 1);
    put32(f + BUILD + 12, 11u << 16);
    put32(f + END, 0x91000400u); /* add x0, x0, #1 */
    put32(f + END + 4, 0xd65f03c0u); /* ret */
    f[4096] = 3;

    mp_image im;
    const uint64_t base = UINT64_C(0x200000000);
    CHECK(mp_image_open(&im, f, SIZE, base));
    CHECK(im.base == base && im.segment_count == 4 && !strcmp(im.install_name, "fixture"));
    uint8_t buf[8] = {0};
    CHECK(!im.sealed && im.text_addr == base + END && im.text_size == 8);
    check_permissions(&im);
    CHECK(mp_image_read(&im, im.text_addr, buf, 8) && !memcmp(buf, f + END, 8));
    CHECK(!mp_image_fetch(&im, im.text_addr, buf, 4));
    CHECK(!mp_image_write(&im, base + END, buf, 4));
    CHECK(!mp_image_fetch(&im, base + 4096, buf, 4));
    CHECK(mp_image_read(&im, base + 4096, buf, 8) && buf[0] == 3);
    CHECK(mp_image_read(&im, base + 4104, buf, 8) && !buf[0]);
    memset(buf, 0xa5, sizeof buf);
    CHECK(!mp_image_read(&im, base + 8191, buf, 2) && buf[0] == 0xa5);
    CHECK(!mp_image_write(&im, base + 8191, buf, 2));
    CHECK(im.segments[1].bytes[4095] == 0);
    CHECK(!mp_image_write(&im, UINT64_MAX, buf, 2));
    CHECK(!mp_image_write(&im, base + 4096, buf, SIZE_MAX));
    CHECK(mp_image_write(&im, base + 4096, buf, 8) && f[4096] == 3);
    mp_image_seal(&im);
    mp_image_seal(&im);
    CHECK(im.sealed);
    check_permissions(&im);
    CHECK(!mp_image_write(&im, base + 4096, buf, 8));
    CHECK(mp_image_read(&im, base + 4096, buf, 8) && buf[7] == 0xa5);
    const uint64_t noncode[] = {base, im.text_addr - 4, im.text_addr + 8,
                                base + 4096, base + 8192, base + 12288};
    for (size_t i = 0; i < sizeof noncode / sizeof *noncode; ++i) {
        CHECK(mp_image_read(&im, noncode[i], buf, 4));
        memset(buf, 0x4b, sizeof buf);
        CHECK(!mp_image_fetch(&im, noncode[i], buf, 4) && buf[0] == 0x4b);
    }
    CHECK(!mp_image_fetch(&im, im.text_addr + 4, buf, 8) && buf[0] == 0x4b);
    CHECK(!mp_image_fetch(&im, im.text_addr, buf, SIZE_MAX));
    CHECK(mp_image_fetch(&im, im.text_addr, buf, 8) && !memcmp(buf, f + END, 8));
    mp_image_close(&im);
    mp_image_close(&im);
    mp_image_seal(&im);
    CHECK(!im.sealed && !im.file && !im.segment_count && !im.text_addr && !im.text_size);
    for (size_t i = 0; i < MP_IMAGE_SEGMENTS; ++i) CHECK(!im.segments[i].bytes);
    CHECK(!mp_image_read(&im, base, buf, 1));
    CHECK(!mp_image_write(&im, base + 8192, buf, 1));
    CHECK(!mp_image_fetch(&im, base + END, buf, 4));

    for (size_t n = 0; n < SIZE; ++n) CHECK(!mp_image_open(&im, f, n, base));
    CHECK(!mp_image_open(&im, f, SIZE, UINT64_MAX - 4095));
    CHECK(!mp_image_open(&im, f, SIZE, 1));
    CHECK(!mp_image_open(&im, NULL, SIZE, base));
    const struct { size_t off; uint32_t value; } invalid[] = {
        {0, 0}, {4, 7}, {8, 2}, {12, 1}, {16, 129}, {20, UINT32_MAX},
        {TEXT + 4, 151}, {TEXT + 64, UINT32_MAX}, {TEXT + 60, 7},
        {TEXT + 72 + 48, 1}, {TEXT + 72 + 52, 64}, {DATA + 24, 0},
        {DATA + 32, UINT32_MAX}, {DATA + 40, 0}, {DATA + 48, 4097},
        {DYLD, 0x80000034u}, {DYLD + 40, 0}, {DYLD + 44, UINT32_MAX},
        {ID + 8, 32}, {ID + 28, UINT32_MAX}, {BUILD + 8, 2}, {BUILD + 20, 1}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        uint8_t *p = f + invalid[i].off, old[4];
        memcpy(old, p, 4);
        put32(p, invalid[i].value);
        CHECK(!mp_image_open(&im, f, SIZE, base));
        CHECK(!im.segment_count && !im.file);
        memcpy(p, old, 4);
    }
    /* Reject W+X even when the two protection fields agree. */
    const size_t segs[] = {TEXT, DATA, RW, LINK};
    for (size_t i = 0; i < sizeof segs / sizeof *segs; ++i) {
        uint8_t *p = f + segs[i] + 56, old[8];
        memcpy(old, p, 8);
        put32(p, 7);
        put32(p + 4, 7);
        CHECK(!mp_image_open(&im, f, SIZE, base) && !im.sealed);
        memcpy(p, old, 8);
    }
    puts("image: permissions, slide, zero fill, truncations and malformed commands passed");
    modern_metadata(f, base);
    cache_lifetime(f, base);
}

static uint8_t *load(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    CHECK(f && !fseek(f, 0, SEEK_END));
    long n = ftell(f);
    CHECK(n > 0 && n <= 4 * 1024 * 1024 && !fseek(f, 0, SEEK_SET));
    *size = (size_t)n;
    uint8_t *p = malloc(*size);
    CHECK(p && fread(p, 1, *size, f) == *size && !fclose(f));
    return p;
}

static void linked(const char *main_path, const char *lib_path) {
    size_t size;
    mp_image app, lib;
    uint8_t *exe = load(main_path, &size);
    CHECK(mp_image_open(&app, exe, size, 0));
    CHECK(app.filetype == MP_IMAGE_EXECUTE && app.entry && app.dependency_count == 1 &&
          !strcmp(app.interpreter, "/usr/lib/dyld") &&
          app.got_size == 8 && !app.linked && !app.segments[0].bytes);
    const int chained = app.chained.size != 0;
    CHECK(chained ? (!app.bind.size && app.exports.size) : (app.bind.size != 0));
    uint8_t buf[8];
    CHECK(!mp_image_fetch(&app, app.entry, buf, 4));
    mp_image_seal(&app);
    check_permissions(&app);
    CHECK(mp_image_fetch(&app, app.entry, buf, 4) && !mp_image_fetch(&app, 0, buf, 4));
    CHECK(!memcmp(buf, exe + (app.entry - app.base), 4));
    uint8_t *dylib = load(lib_path, &size);
    CHECK(mp_image_open(&lib, dylib, size, UINT64_C(0x200000000)));
    CHECK(lib.filetype == MP_IMAGE_DYLIB && !lib.interpreter[0] && !lib.entry &&
          lib.init_count == 1 &&
          !strcmp(lib.install_name, app.dependencies[0]) && !lib.linked && lib.exports.size);
    CHECK(chained == (lib.chained.size != 0) && lib.data_size >= 8);
    CHECK(chained ? !lib.rebase.size : (lib.rebase.size != 0));
    const size_t width = lib.init_is_offset ? 4 : 8;
    CHECK(mp_image_read(&lib, lib.init_addr, buf, width));
    mp_image_seal(&lib);
    check_permissions(&lib);
    CHECK(!mp_image_fetch(&lib, lib.init_addr, buf, 4));
    CHECK(mp_image_fetch(&lib, lib.text_addr, buf, 4));
    CHECK(!memcmp(buf, dylib + (lib.text_addr - lib.base), 4));
    CHECK(!mp_image_write(&lib, lib.init_addr, buf, width));
    if (lib.init_is_offset) {
        /* Probe an invalid target in the real linked table, after close. */
        const size_t off = (size_t)(lib.init_addr - lib.base);
        mp_image_close(&lib);
        put32(dylib + off, UINT32_MAX);
        CHECK(!mp_image_open(&lib, dylib, size, UINT64_C(0x200000000)));
    }
    mp_image_close(&lib);
    mp_image_close(&app);
    free(dylib);
    free(exe);
    printf("image: linked ARM64 %s executable, dependency and initializer metadata passed\n",
           chained ? "chained" : "classic");
}

/* Read only the project fixture. This parser test never runs file contents. */
static void dylinker_file(const char *path) {
    size_t size;
    uint8_t *file = load(path, &size), word[4];
    const uint64_t slides[] = {0, UINT64_C(0x300000000)};
    for (size_t i = 0; i < sizeof slides / sizeof *slides; ++i) {
        mp_image im;
        CHECK(mp_image_open(&im, file, size, slides[i]));
        CHECK(im.filetype == MP_IMAGE_DYLINKER && im.segment_count == 2 &&
              !strcmp(im.install_name, "/usr/lib/dyld") && !im.interpreter[0]);
        CHECK(!im.dependency_count && !im.init_count && !im.linked && !im.sealed);
        CHECK(im.base == slides[i] && im.entry == im.base + 0x400);
        CHECK(!mp_image_fetch(&im, im.entry, word, 4));
        mp_image_seal(&im);
        check_permissions(&im);
        CHECK(mp_image_fetch(&im, im.entry, word, 4) && !memcmp(word, file + 0x400, 4));
        CHECK(!mp_image_write(&im, im.entry, word, 4));
        CHECK(!mp_image_fetch(&im, im.base, word, 4));
        CHECK(!mp_image_fetch(&im, im.text_addr + im.text_size, word, 4));
        CHECK(!mp_image_fetch(&im, im.base + 0x4000, word, 4));
        mp_image_close(&im);
    }
    free(file);
    puts("image: standalone MH_DYLINKER entry and sealed text at two slides passed");
}

int main(int argc, char **argv) {
    CHECK(argc >= 1 && argc <= 3);
    unit();
    dylinker_unit();
    bootstrap_unit();
    if (argc == 2) dylinker_file(argv[1]);
    if (argc == 3) linked(argv[1], argv[2]);
    return 0;
}
