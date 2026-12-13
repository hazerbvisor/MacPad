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
          app.bind.size && !app.segments[0].bytes);
    uint8_t buf[8];
    CHECK(!mp_image_fetch(&app, app.entry, buf, 4));
    mp_image_seal(&app);
    check_permissions(&app);
    CHECK(mp_image_fetch(&app, app.entry, buf, 4) && !mp_image_fetch(&app, 0, buf, 4));
    CHECK(!memcmp(buf, exe + (app.entry - app.base), 4));
    uint8_t *dylib = load(lib_path, &size);
    CHECK(mp_image_open(&lib, dylib, size, UINT64_C(0x200000000)));
    CHECK(lib.filetype == MP_IMAGE_DYLIB && !lib.entry && lib.init_count == 1 &&
          !strcmp(lib.install_name, app.dependencies[0]) && lib.rebase.size && lib.exports.size);
    CHECK(mp_image_read(&lib, lib.init_addr, buf, sizeof buf));
    mp_image_seal(&lib);
    check_permissions(&lib);
    CHECK(!mp_image_fetch(&lib, lib.init_addr, buf, 4));
    CHECK(mp_image_fetch(&lib, lib.text_addr, buf, 4));
    CHECK(!memcmp(buf, dylib + (lib.text_addr - lib.base), 4));
    CHECK(!mp_image_write(&lib, lib.init_addr, buf, sizeof buf));
    mp_image_close(&lib);
    mp_image_close(&app);
    free(dylib);
    free(exe);
    puts("image: linked macOS ARM64 executable, dependency and initializer metadata passed");
}

int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 3);
    unit();
    if (argc == 3) linked(argv[1], argv[2]);
    return 0;
}
