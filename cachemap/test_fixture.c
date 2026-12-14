#include "test_fixture.h"

#include <string.h>

#define BASE UINT64_C(0x180000000)
#define IMAGE (BASE + 3 * PAGE + 512)
#define LOADER (BASE + 7 * PAGE)
enum {
    PAGE = 16384, SPAN = 10 * PAGE,
    MAP = 552, SUB = 608, TABLE = 736, PATH = 800, TRIE = 864,
    ENTRY = 256, SEG = 32, SECTION = SEG + 72, ID = SECTION + 80, UUID = ID + 32
};
static const char name[] = "/mp/libProbe.dylib";

/* probe.s: assembled independently with test.sh --assemble. */
static const uint32_t bootstrap[] = {
    0xd28024d0,0x910003e0,0xd4001001,0x54000102,0xb50000e0,0xf94003e9,
    0xf940712a,0xcb0a012b,0xf940412c,0x8b0b018c,0xd61f0180,0xd2800000,0xd65f03c0
};
static const uint32_t restart[] = {
    0xb941c12d,0x8b0d012d,0xf94001ad,0x8b0b01ad,0xb9400dae,0x710019df,
    0x54000121,0x3941c1ae,0x710015df,0x540000c1,0x9140812f,0xf94001e0,
    0x91000800,0xf90001e0,0xd65f03c0,0xd2800000,0xd65f03c0
};

static void put(uint8_t *p, uint64_t v, size_t n) {
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static void words(uint8_t *p, const uint32_t *code, size_t n) {
    for (size_t i = 0; i < n; i += 4) put(p + i, code[i/4], 4);
}

_Static_assert(sizeof bootstrap == MP_CACHEMAP_FIXTURE_BOOTSTRAP, "bootstrap length");
_Static_assert(sizeof restart == MP_CACHEMAP_FIXTURE_RESTART, "restart length");

void mp_cachemap_fixture_probe(uint8_t *bootstrap_out, uint8_t *restart_out) {
    if (bootstrap_out) words(bootstrap_out, bootstrap, sizeof bootstrap);
    if (restart_out) words(restart_out, restart, sizeof restart);
}

static void member(uint8_t *p, unsigned id, unsigned count) {
    memcpy(p, "dyld_v1   arm64", 16);
    put(p + 16, MAP, 4);
    put(p + 20, count, 4);
    p[88] = (uint8_t)id;
    p[104] = 2;
    p[216] = p[456] = 1;
    put(p + 224, BASE, 8);
    put(p + 232, SPAN, 8);
    put(p + 240, 2 * PAGE, 8);
}

static void mapping(uint8_t *p, unsigned row, unsigned page, uint8_t prot) {
    uint8_t *m = p + MAP + 32 * row;
    put(m, BASE + page * PAGE, 8);
    put(m + 8, PAGE, 8);
    put(m + 16, row * PAGE, 8);
    m[24] = m[28] = prot;
}

static void header(uint8_t *p, uint32_t type, uint32_t commands, uint64_t va,
                   uint64_t offset, uint64_t size) {
    put(p, 0xfeedfacf, 4);
    put(p + 4, 0x0100000c, 4);
    put(p + 12, type, 4);
    put(p + 16, 3, 4);
    put(p + 20, commands, 4);
    p[SEG] = 0x19;
    p[SEG + 4] = type == 7 ? 152 : 72;
    memcpy(p + SEG + 8, "__TEXT", 6);
    put(p + SEG + 24, va, 8);
    put(p + SEG + 32, size, 8);
    put(p + SEG + 40, offset, 8);
    put(p + SEG + 48, size, 8);
    p[SEG + 56] = p[SEG + 60] = 5;
}

/* VM pages: [main R] - [library R RX] - [loader R] - [RX RW R].
 * File offsets start at zero for each member. No VM holes in the files. */
void mp_cachemap_fixture(uint8_t *p, mp_cachemeta_file *files) {
    uint8_t *lib = p + PAGE, *ld = p + 3 * PAGE;
    memset(p, 0, MP_CACHEMAP_FIXTURE_BYTES);
    files[0] = (mp_cachemeta_file){p, PAGE};
    files[1] = (mp_cachemeta_file){lib, 2 * PAGE};
    files[2] = (mp_cachemeta_file){ld, 4 * PAGE};
    member(p, 1, 1);
    member(lib, 2, 2);
    member(ld, 3, 4);
    mapping(p, 0, 0, 1);
    mapping(lib, 0, 2, 1);
    mapping(lib, 1, 3, 5);
    mapping(ld, 0, 5, 1);
    mapping(ld, 1, 7, 5);
    mapping(ld, 2, 8, 3);
    mapping(ld, 3, 9, 1);
    ld[MAP + 3 * 32 + 24] = 3; /* Maximum RW, initially R, never promoted. */
    ld[2 * PAGE] = 40;

    put(p + 392, SUB, 4);
    p[396] = 2;
    p[SUB] = 2;
    put(p + SUB + 16, 2 * PAGE, 8);
    memcpy(p + SUB + 24, ".01", 4);
    p[SUB + 56] = 3;
    put(p + SUB + 56 + 16, 5 * PAGE, 8);
    memcpy(p + SUB + 56 + 24, ".02", 4);
    put(p + 120, LOADER, 8);
    put(p + 128, LOADER + ENTRY, 8);
    put(p + 448, TABLE, 4);
    p[452] = 1;
    put(p + TABLE, IMAGE, 8);
    put(p + TABLE + 24, PATH, 4);
    memcpy(p + PATH, name, sizeof name);

    /* The main index is cross-checked against a trie in a different file. */
    put(p + 264, BASE + 2 * PAGE + TRIE, 8);
    put(p + 272, 6 + sizeof name, 8);
    lib[TRIE + 1] = 1;
    memcpy(lib + TRIE + 2, name, sizeof name);
    lib[TRIE + 2 + sizeof name] = 3 + sizeof name;
    lib[TRIE + 3 + sizeof name] = 1;
    uint8_t *image = lib + PAGE + 512;
    const uint32_t id_size = (24 + sizeof name + 7) & ~7u;
    header(image, 6, 72 + 24 + id_size, IMAGE, PAGE + 512, 512);
    put(image + 24, 0x80000000, 4);
    image[104] = 0x1b;
    image[108] = 24;
    image[112] = 5;
    image[128] = 0x0d;
    put(image + 132, id_size, 4);
    image[136] = 24;
    memcpy(image + 152, name, sizeof name);

    uint8_t *h = ld + PAGE;
    header(h, 7, 208, LOADER, PAGE, PAGE);
    h[SEG + 64] = 1;
    memcpy(h + SECTION, "__text", 6);
    memcpy(h + SECTION + 16, "__TEXT", 6);
    put(h + SECTION + 32, LOADER + ENTRY, 8);
    put(h + SECTION + 40, sizeof restart, 8);
    put(h + SECTION + 48, PAGE + ENTRY, 4);
    h[SECTION + 52] = 2;
    put(h + SECTION + 64, 0x80000400, 4);
    h[ID] = 15;
    h[ID + 4] = 32;
    h[ID + 8] = 12;
    memcpy(h + ID + 12, "/usr/lib/dyld", 14);
    h[UUID] = 0x1b;
    h[UUID + 4] = 24;
    h[UUID + 8] = 4;
    mp_cachemap_fixture_probe(NULL, h + ENTRY);
}

void mp_cachemap_fixture_config(uint8_t *bytes, uint8_t *page) {
    put(bytes + 496, 6 * PAGE, 8);
    put(bytes + 504, PAGE, 8);
    if (page) {
        const char path[] = "/Examples/Caches/Cache64a";
        memset(page, 0, PAGE);
        memcpy(page, "dyld_data    v3", 16);
        put(page + 16, 0x4d50, 8);
        put(page + 24, 42, 8);
        put(page + 36, 80, 4);
        put(page + 48, 1, 8);
        put(page + 64, 2, 8);
        memcpy(page + 80, path, sizeof path);
    }
}

mp_cachemap_pin mp_cachemap_fixture_pin(const mp_cachemeta_file *reference, uint64_t slide) {
    return (mp_cachemap_pin){
        .cache = {{1}, MP_CACHEMETA_ARM64, 2, 1}, .bootstrap = {{4}, BASE, slide},
        .start = BASE + slide, .size = SPAN, .name = name, .name_size = sizeof name - 1,
        .image_uuid = {5}, .reference = reference, .count = MP_CACHEMAP_FIXTURE_FILES
    };
}
