#include "test_fixture.h"
#include "../guestdata/mp_guestdata.h"
#ifdef MP_CACHEMAP_REPLAY
#include "../jitreplay/mp_replay.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "cachemap:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define BASE UINT64_C(0x180000000)
#define START UINT64_C(0x100000000)
#define STACK UINT64_C(0x700000000)
#define IMAGE (BASE + 3 * PAGE + 512)
#define LOADER (BASE + 7 * PAGE)
enum {
    PAGE = 16384, FILES = MP_CACHEMAP_FIXTURE_FILES, BYTES = MP_CACHEMAP_FIXTURE_BYTES,
    SPAN = 10 * PAGE, MAP = 552, TRIE = 864, ENTRY = 256
};

typedef struct {
    mp_guestdata_t local;
    mp_cachemap *map;
    unsigned copyouts;
} guest;

static int fetch(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    guest *g = ctx;
    return mp_guestdata_fetch(&g->local, a, b, n) == MP_GUESTDATA_OK ||
           mp_cachemap_fetch(g->map, a, b, n);
}

static int load(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    guest *g = ctx;
    return mp_guestdata_read(&g->local, a, b, n) == MP_GUESTDATA_OK ||
           mp_cachemap_read(g->map, a, b, n);
}

static int store(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    guest *g = ctx;
    return mp_guestdata_write(&g->local, a, b, n) == MP_GUESTDATA_OK ||
           mp_cachemap_write(g->map, a, b, n);
}

static int copyout(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    guest *g = ctx;
    ++g->copyouts;
    return mp_guestdata_write(&g->local, a, b, n) == MP_GUESTDATA_OK;
}

static void setup(guest *g, mp_cachemap *map) {
    uint8_t code[MP_CACHEMAP_FIXTURE_BOOTSTRAP], canary[16];
    mp_cachemap_fixture_probe(code, NULL);
    memset(canary, 0xa5, sizeof canary);
    *g = (guest){.map = map};
    mp_guestdata_init(&g->local);
    CHECK(mp_guestdata_add(&g->local, START, sizeof code, MP_GUESTDATA_RX, code) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(&g->local, STACK, 16, MP_GUESTDATA_RW, canary) == MP_GUESTDATA_OK);
}

static void query_failures(mp_cachemap *map, uint64_t base) {
    guest g;
    setup(&g, map);
    uint8_t before[sizeof g.local];
    memcpy(before, &g.local, sizeof before);
    const struct {
        uint64_t selector, address;
        mp_darwin_result result;
        unsigned calls;
    } cases[] = {
        {294, 0, MP_DARWIN_UNSUPPORTED, 0},
        {294, UINT64_MAX, MP_DARWIN_UNSUPPORTED, 0},
        {UINT64_C(0x100000126), STACK, MP_DARWIN_UNSUPPORTED, 0},
        {294, STACK + 9, MP_DARWIN_RESUME, 1},
        {294, START, MP_DARWIN_RESUME, 1},
        {294, UINT64_MAX - 6, MP_DARWIN_RESUME, 0},
        {294, base - 7, MP_DARWIN_RESUME, 0},
        {294, base + PAGE, MP_DARWIN_RESUME, 0},
        {294, base + 8 * PAGE, MP_DARWIN_RESUME, 0}
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        mp_cpu cpu = {.pc = START + 8, .x = {cases[i].address, 93}, .nzcv = 0x10000000};
        cpu.x[16] = cases[i].selector;
        mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, 1, fetch, load, store, &g);
        CHECK(stop == MP_CPU_SVC);
        mp_darwin_trap t = {.pc = 55};
        g.copyouts = 0;
        CHECK(mp_cachemap_query(NULL, &cpu, stop, fetch, copyout, &g, &t) == MP_DARWIN_INVALID);
        CHECK(mp_cachemap_query(map, &cpu, MP_CPU_LIMIT, fetch, copyout, &g, &t) == MP_DARWIN_INVALID);
        CHECK(mp_cachemap_query(map, &cpu, stop, fetch, NULL, &g, &t) == MP_DARWIN_INVALID);
        CHECK(t.pc == 55 && cpu.x[1] == 93 && !g.copyouts);
        CHECK(mp_cachemap_query(map, &cpu, stop, fetch, copyout, &g, &t) == cases[i].result);
        CHECK(cpu.pc == START + 12 && t.pc == START + 8 && g.copyouts == cases[i].calls);
        if (cases[i].result == MP_DARWIN_RESUME)
            CHECK(cpu.x[0] == 14 && !cpu.x[1] && cpu.nzcv == 0x30000000);
        else CHECK(cpu.x[0] == cases[i].address && cpu.x[1] == 93 && cpu.nzcv == 0x10000000);
        CHECK(!memcmp(before, &g.local, sizeof before));
    }
}

static int capture(void *ctx, mp_cpu *state, const uint8_t *bytes, size_t n) {
    (void)ctx;
    (void)state;
    for (size_t i = 0; i < n; ++i) printf("%02x", (unsigned)bytes[i]);
    putchar('\n');
    return 0;
}

/* The harness supplies neither the in-cache entry nor the dependent image
 * address. Only the guest reads those pointers and computes their slide. */
static mp_cpu run(mp_cachemap *map, uint64_t slide, mp_cpu_backend backend, void *context) {
    guest g;
    setup(&g, map);
    mp_cpu c = {.pc = START, .sp = STACK, .x = {0, 79}, .nzcv = 0xf0000000u};
    mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(&c, 32, fetch, load, store, &g, backend, context);
    CHECK(stop == MP_CPU_SVC && c.pc == START + 12 && c.x[16] == 294 && c.x[0] == STACK);
    mp_darwin_trap t;
    CHECK(mp_cachemap_query(map, &c, stop, fetch, copyout, &g, &t) == MP_DARWIN_RESUME);
    CHECK(t.pc == START + 8 && t.raw_x16 == 294 && t.kind == MP_DARWIN_BSD && g.copyouts == 1);
    CHECK(!c.x[0] && !c.x[1] && c.nzcv == 0xd0000000u && c.pc == t.resume_pc);
    CHECK(mp_cpu_run_mapped_with_backend(&c, 64, fetch, load, store, &g, backend, context)
          == MP_CPU_EXIT);
    CHECK(c.x[9] == BASE + slide && c.x[11] == slide && c.x[12] == LOADER + ENTRY + slide);
    CHECK(c.x[13] == IMAGE + slide && c.x[15] == BASE + 8 * PAGE + slide);
    CHECK(c.pc == LOADER + ENTRY + slide + 14 * 4 && c.x[0] == 42);
    uint8_t contents[8], expected[8] = {42};
    CHECK(mp_cachemap_read(map, c.x[15], contents, sizeof contents) &&
          !memcmp(contents, expected, sizeof contents));
    return c;
}

static void boundaries(mp_cachemap *map, uint64_t slide) {
    mp_cachemap_info i;
    CHECK(mp_cachemap_describe(map, &i) && i.start == BASE + slide && i.size == SPAN);
    CHECK(i.loader.header_va == LOADER + slide && i.loader.entry_va == LOADER + slide + ENTRY);
    CHECK(i.loader.file_index == 2 && i.loader.header_offset == PAGE &&
          i.loader.entry_offset == PAGE + ENTRY && i.loader.text_size == MP_CACHEMAP_FIXTURE_RESTART);
    CHECK(i.image_va == IMAGE + slide);
    const uint64_t text = i.loader.text_va, rw = i.start + 8 * PAGE;
    const uint64_t denied[] = {0, i.start, i.start + PAGE, i.image_va, i.loader.header_va,
                               text - 4, text + 1, text + MP_CACHEMAP_FIXTURE_RESTART, rw, UINT64_MAX - 3};
    uint8_t data[16], before[16];
    memset(data, 0xa5, sizeof data);
    memcpy(before, data, sizeof before);
    for (size_t j = 0; j < sizeof denied / sizeof *denied; ++j) {
        CHECK(!mp_cachemap_fetch(map, denied[j], data, 4));
        mp_cpu cpu = {.pc = denied[j]};
        CHECK(mp_cpu_run_mapped(&cpu, 1, mp_cachemap_fetch, mp_cachemap_read,
                                 mp_cachemap_write, map) == MP_CPU_FAULT);
        CHECK(cpu.pc == denied[j]);
    }
    CHECK(!mp_cachemap_fetch(map, text, data, 8));
    CHECK(!mp_cachemap_read(map, i.start + PAGE, data, 1));
    CHECK(!mp_cachemap_read(map, i.start - 1, data, 2));
    CHECK(!mp_cachemap_read(map, i.start + SPAN, data, 1));
    CHECK(!mp_cachemap_read(map, i.start, data, SIZE_MAX));
    CHECK(!mp_cachemap_read(map, i.start, data, 0));
    CHECK(!mp_cachemap_read(map, rw - 1, data, 2));
    CHECK(!mp_cachemap_read(map, rw + PAGE - 1, data, 2));
    CHECK(!memcmp(data, before, sizeof data));
    CHECK(!mp_cachemap_write(map, i.start, data, 1));
    CHECK(!mp_cachemap_write(map, i.image_va, data, 1));
    CHECK(!mp_cachemap_write(map, text, data, 4));
    CHECK(!mp_cachemap_write(map, rw + PAGE, data, 1));
    CHECK(!mp_cachemap_write(map, rw, data, 0));
    CHECK(!mp_cachemap_write(map, rw + PAGE - 8, data, 16));
    CHECK(mp_cachemap_read(map, rw + PAGE - 8, data, 8));
    const uint8_t zero[8] = {0};
    CHECK(!memcmp(data, zero, 8));
    CHECK(mp_cachemap_write(map, rw + PAGE - 8, before, 8));
    CHECK(mp_cachemap_read(map, rw + PAGE - 8, data, 8) && !memcmp(before, data, 8));
    CHECK(mp_cachemap_fetch(map, text + MP_CACHEMAP_FIXTURE_RESTART - 4, data, 4));
    CHECK(mp_cachemap_read(map, i.start + SPAN - 1, data, 1));
    /* A real guest store to the RX dependency must fault before retirement. */
    mp_cpu c = {.pc = text + 13 * 4, .x = {99}};
    c.x[15] = i.image_va;
    CHECK(mp_cpu_run_mapped(&c, 2, mp_cachemap_fetch, mp_cachemap_read, mp_cachemap_write,
                             map) == MP_CPU_FAULT && c.pc == text + 13 * 4);
}

static void reject(mp_cachemeta_file files[FILES], mp_cachemap_pin pin, mp_cachemap_status want) {
    mp_cachemap *map = NULL;
    CHECK(mp_cachemap_open(&map, files, FILES, &pin) == want && !map);
}

static void admission(uint8_t *src, uint8_t *ref, mp_cachemeta_file files[FILES],
                      mp_cachemap_pin pin) {
    mp_cachemap_pin p = pin;
    p.reference = files;
    reject(files, p, MP_CACHEMAP_IDENTITY);
    p = pin; p.name = "/absent"; p.name_size = 7;
    reject(files, p, MP_CACHEMAP_DEPENDENCY);
    p = pin; p.image_uuid[15] ^= 1;
    reject(files, p, MP_CACHEMAP_DEPENDENCY);
    p = pin; p.bootstrap.image_uuid[15] ^= 1;
    reject(files, p, MP_CACHEMAP_LOADER);
    p = pin; p.cache.uuid[15] ^= 1;
    reject(files, p, MP_CACHEMAP_MEMBERS);
    p = pin; p.start += PAGE;
    reject(files, p, MP_CACHEMAP_LAYOUT);
    p = pin; p.size -= PAGE;
    reject(files, p, MP_CACHEMAP_LAYOUT);
    p = pin; p.start += 4096; p.bootstrap.slide = 4096;
    reject(files, p, MP_CACHEMAP_LAYOUT);
    p = pin; p.start += 3 * PAGE; p.bootstrap.slide = 3 * PAGE;
    reject(files, p, MP_CACHEMAP_LOADER);
    p = pin; p.count = 2;
    reject(files, p, MP_CACHEMAP_ARGUMENT);
    const size_t stale[] = {TRIE, 2 * PAGE + 512 + 112, 4 * PAGE + ENTRY, 5 * PAGE, BYTES - 1};
    for (size_t i = 0; i < sizeof stale / sizeof *stale; ++i) {
        src[stale[i]] ^= 1;
        reject(files, pin, MP_CACHEMAP_IDENTITY);
        src[stale[i]] ^= 1;
    }

    /* Even an independently supplied matching reference cannot bless a bad
     * trie, an alias, an invalid permission or a partial final page. */
    const struct { size_t off; uint8_t value; mp_cachemap_status want; } malformed[] = {
        {PAGE + TRIE + 2, 'x', MP_CACHEMAP_DEPENDENCY},
        {3 * PAGE + MAP + 32 + 24, 7, MP_CACHEMAP_MEMBERS},
        {3 * PAGE + MAP + 32 + 28, 1, MP_CACHEMAP_LOADER},
        {3 * PAGE + MAP + 96 + 9, 32, MP_CACHEMAP_LAYOUT},
        {MAP + 24, 3, MP_CACHEMAP_LAYOUT}
    };
    for (size_t i = 0; i < sizeof malformed / sizeof *malformed; ++i) {
        size_t off = malformed[i].off;
        uint8_t old = src[off];
        src[off] = ref[off] = malformed[i].value;
        if (off == MAP + 24) src[off + 4] = ref[off + 4] = 3;
        reject(files, pin, malformed[i].want);
        src[off] = ref[off] = old;
        if (off == MAP + 24) src[off + 4] = ref[off + 4] = 1;
    }
    p = pin; p.image_uuid[0] = 4;
    src[2 * PAGE + 512 + 112] = ref[2 * PAGE + 512 + 112] = 4;
    reject(files, p, MP_CACHEMAP_IDENTITY);
    src[2 * PAGE + 512 + 112] = ref[2 * PAGE + 512 + 112] = 5;

    for (size_t i = 0; i < FILES; ++i) {
        size_t size = files[i].size;
        for (size_t n = 0; n < size; ++n) {
            files[i].size = n;
            reject(files, pin, MP_CACHEMAP_MEMBERS);
        }
        files[i].size = size;
    }
}

static void config_page(void) {
    static uint8_t input[BYTES], reference[BYTES], data[PAGE], expected[PAGE], result[PAGE];
    mp_cachemeta_file files[FILES], refs[FILES];
    mp_cachemap_fixture(input, files);
    mp_cachemap_fixture(reference, refs);
    mp_cachemap_fixture_config(input, data);
    mp_cachemap_fixture_config(reference, expected);
    mp_cachemap_pin p = mp_cachemap_fixture_pin(refs, PAGE);
    const uint64_t destination = p.bootstrap.region_base + 6 * PAGE;
    const uint64_t va = p.start + 6 * PAGE;
    const mp_cachemeta_file page = {data, PAGE};
    mp_cachemap *map = NULL;
    reject(files, p, MP_CACHEMAP_ARGUMENT); /* Declaration w/o page or pin. */
    p.config_reference = (mp_cachemeta_file){expected, PAGE};
    reject(files, p, MP_CACHEMAP_ARGUMENT); /* Pin cannot replace source. */
#define REJECT_PAGE(addr, src, status) do { \
    CHECK(mp_cachemap_open_configured(&map, files, FILES, &p, (addr), (src)) == (status) && !map); \
} while (0)
    REJECT_PAGE(va, page, MP_CACHEMAP_LAYOUT); /* Already slid. */
    REJECT_PAGE(destination + 1, page, MP_CACHEMAP_LAYOUT);
    REJECT_PAGE(destination, p.config_reference, MP_CACHEMAP_IDENTITY);
    REJECT_PAGE(destination, files[0], MP_CACHEMAP_IDENTITY);
    REJECT_PAGE(destination, ((mp_cachemeta_file){data, PAGE - 1}), MP_CACHEMAP_ARGUMENT);
    const size_t edits[] = {0, 15, 16, 36, 42, 64, 80, PAGE - 1};
    for (size_t i = 0; i < sizeof edits / sizeof *edits; ++i) {
        data[edits[i]] ^= 1;
        REJECT_PAGE(destination, page, MP_CACHEMAP_IDENTITY);
        data[edits[i]] ^= 1;
    }
    /* Do not trust even a matching test reference for a clashing, oversized,
     * unaligned, wrapping or out-of-bounds reservation. */
    const unsigned invalid[] = {2, 3, 5, 7, 8, 9, 10, 11};
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        input[497] = reference[497] = (uint8_t)(invalid[i] << 6);
        input[498] = reference[498] = (uint8_t)(invalid[i] >> 2);
        REJECT_PAGE(p.bootstrap.region_base + invalid[i] * PAGE, page, MP_CACHEMAP_LAYOUT);
    }
    mp_cachemap_fixture_config(input, NULL);
    mp_cachemap_fixture_config(reference, NULL);
    const size_t bad[] = {496, 503, 504, 505, 511};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        input[bad[i]] ^= 1;
        reference[bad[i]] ^= 1;
        REJECT_PAGE(destination, page, MP_CACHEMAP_LAYOUT);
        input[bad[i]] ^= 1;
        reference[bad[i]] ^= 1;
    }
#undef REJECT_PAGE
    CHECK(mp_cachemap_open_configured(&map, files, FILES, &p, destination, page) == MP_CACHEMAP_OK);
    memset(data, 0xa5, sizeof data);
    mp_cachemap_info info;
    CHECK(mp_cachemap_describe(map, &info) && info.config_va == va);
    CHECK(!mp_cachemap_write(map, va, data, 1) && !mp_cachemap_fetch(map, va, result, 4) &&
          !mp_cachemap_read(map, va - 1, result, 2) &&
          !mp_cachemap_read(map, va + PAGE - 1, result, 2) &&
          !mp_cachemap_read(map, va, result, SIZE_MAX) &&
          mp_cachemap_read(map, va, result, PAGE) && !memcmp(result, expected, PAGE));
    mp_cachemap_close(&map);
    CHECK(!mp_cachemap_read(map, va, result, PAGE));
}

int main(int argc, char **argv) {
    const int trace = argc == 2 && !strcmp(argv[1], "--capture");
    if (argc == 2 && !strcmp(argv[1], "--emit")) {
        uint8_t code[MP_CACHEMAP_FIXTURE_BOOTSTRAP + MP_CACHEMAP_FIXTURE_RESTART];
        mp_cachemap_fixture_probe(code, code + MP_CACHEMAP_FIXTURE_BOOTSTRAP);
        CHECK(fwrite(code, 1, sizeof code, stdout) == sizeof code);
        return 0;
    }
    if (argc != 1 && !trace) return 2;
    static uint8_t raw[BYTES + 1], trusted[BYTES + 1];
    uint8_t *src = raw + 1, *ref = trusted + 1; /* Exercise unaligned file bases. */
    mp_cachemeta_file files[FILES], reference[FILES];
    mp_cachemap_fixture(src, files);
    mp_cachemap_fixture(ref, reference);
    mp_cachemap_pin p = mp_cachemap_fixture_pin(reference, 0);
    if (!trace) {
        admission(src, ref, files, p);
        config_page();
    }
    for (size_t slide = 0; slide <= 2 * PAGE; slide += PAGE) {
        p = mp_cachemap_fixture_pin(reference, slide);
        mp_cachemap *a = NULL, *b = NULL;
        CHECK(mp_cachemap_open(&a, files, FILES, &p) == MP_CACHEMAP_OK && a);
        if (trace) {
            run(a, slide, capture, NULL);
            mp_cachemap_close(&a);
            return 0;
        }
        CHECK(mp_cachemap_open(&a, files, FILES, &p) == MP_CACHEMAP_ARGUMENT);
        CHECK(mp_cachemap_open(&b, files, FILES, &p) == MP_CACHEMAP_OK && b);
        memset(src, 0, BYTES); /* No storage borrowed from input after open. */
        memset(ref, 0xff, BYTES);
        boundaries(a, slide);
        query_failures(a, p.start);
        mp_cpu first = run(a, slide, NULL, NULL);
        uint8_t private_byte;
        CHECK(mp_cachemap_read(b, p.start + 8 * PAGE, &private_byte, 1) && private_byte == 40);
        CHECK(mp_cachemap_read(b, p.start + 9 * PAGE - 1, &private_byte, 1) && !private_byte);
        mp_cachemap_close(&a);
        CHECK(!a && !mp_cachemap_read(a, p.start, &private_byte, 1));
        mp_cachemap_close(&a);
#ifdef MP_CACHEMAP_REPLAY
        mp_replay_stats stats = {0};
        mp_cpu second = run(b, slide, mp_replay_backend, &stats);
        CHECK(stats.accepted > 0 && !stats.declined);
        printf("cachemap: slide %zu, %zu translated arithmetic blocks, 0 misses\n", slide, stats.accepted);
#else
        mp_cpu second = run(b, slide, NULL, NULL);
#endif
        CHECK(!memcmp(first.x, second.x, sizeof first.x) && first.pc == second.pc &&
              first.nzcv == second.nzcv && first.sp == second.sp && first.tpidr_el0 == second.tpidr_el0);
        mp_cachemap_close(&b);
        mp_cachemap_fixture(src, files);
        mp_cachemap_fixture(ref, reference);
    }
    printf("cachemap: 3 members, 3 slides, mapped query, guest restart, private RW, %u truncations passed\n",
           (unsigned)BYTES);
    return 0;
}
