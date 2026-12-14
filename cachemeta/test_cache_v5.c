#include "mp_cache_v5.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Original sparse metadata. The declared 4 GiB text extent, data pages,
 * signatures, suffixes and gaps have no backing storage and cannot be read. */
enum {
    P = MP_CACHE_V5_PAGE, MAP = 552, TABLE = 1208, CHILD = 1400,
    TAIL = 256, FIRST = 64, SECOND = FIRST + 58
};
#define BASE UINT64_C(0x180000000)
#define BIG (UINT64_C(1) << 32)
#define STUB (BASE + BIG + 256 * P)
#define START (BASE + 2 * P)
#define DATA (START + BIG + P)
#define LINK (BIG + 18 * P)
#define VM_LINK (DATA + 18 * P)

typedef struct {
    uint8_t header[3][1600], tail[TAIL];
    uint64_t sizes[3];
    unsigned calls, fail, start_calls;
} sample;

static sample f;
static mp_cache_v5_report r;
static const mp_cache_v5_report zero;
static const mp_cachemeta_target target = {{1}, MP_CACHEMETA_ARM64E, 2, 0};
static const mp_cache_v5_source *source;

static void put(uint8_t *p, uint64_t value, size_t n) {
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static void header(size_t i, uint64_t address, unsigned count, uint64_t bytes) {
    uint8_t *b = f.header[i];
    f.sizes[i] = bytes + 128;
    memcpy(b, "dyld_v1  arm64e", 16);
    put(b + 16, MAP, 4);
    put(b + 20, count, 4);
    put(b + 40, bytes, 8);
    put(b + 48, 128, 8);
    b[88] = (uint8_t)(i + 1);
    b[104] = 2;
    b[216] = 1;
    put(b + 224, address, 8);
    put(b + 312, TABLE, 4);
    put(b + 316, count, 4);
    b[456] = i == 2; /* universal child, not the main's development subtype */
}

static void mapping(size_t i, unsigned j, uint64_t address, uint64_t bytes,
                    uint64_t file, uint8_t maximum, uint8_t initial, uint8_t flags) {
    uint8_t *row = f.header[i] + MAP + 32 * j;
    uint8_t *other = f.header[i] + TABLE + 56 * j;
    put(row, address, 8);
    put(row + 8, bytes, 8);
    put(row + 16, file, 8);
    row[24] = maximum;
    row[28] = initial;
    memcpy(other, row, 24);
    other[40] = flags;
    memcpy(other + 48, row + 24, 8);
}

static void slide(unsigned j, size_t offset, unsigned count) {
    uint8_t *entry = f.header[2] + TABLE + 56 * j;
    put(entry + 24, LINK + offset, 8);
    put(entry + 32, 24 + 2 * count, 8);
    uint8_t *b = f.tail + offset;
    put(b, 5, 4);
    put(b + 4, P, 4);
    put(b + 8, count, 4);
    put(b + 16, BASE, 8);
    memset(b + 24, 0xff, 2 * count);
}

static void build(void) {
    memset(&f, 0, sizeof f);
    header(0, BASE, 1, P);
    header(1, STUB, 1, 2 * P);
    header(2, START, 4, LINK + P);
    put(f.header[0] + 232, STUB + 2 * P - BASE, 8);
    put(f.header[0] + 240, 4 * P, 8);
    put(f.header[0] + 392, CHILD, 4);
    f.header[0][396] = 2;
    f.header[0][CHILD] = 2;
    put(f.header[0] + CHILD + 16, STUB - BASE, 8);
    f.header[0][CHILD + 56] = 3;
    put(f.header[0] + CHILD + 72, START - BASE, 8);
    mapping(0, 0, BASE, P, 0, 5, 5, 0);
    mapping(1, 0, STUB, 2 * P, 0, 5, 5, 8);
    mapping(2, 0, START, BIG, 0, 5, 5, 0);
    mapping(2, 1, DATA, 17 * P, BIG, 3, 3, 1);
    mapping(2, 2, DATA + 17 * P, P, BIG + 17 * P, 3, 1, 4);
    mapping(2, 3, VM_LINK, P, LINK, 1, 1, 0);
    slide(1, FIRST, 17);
    slide(2, SECOND, 1);
    put(f.tail + FIRST + 24, 0, 2);
    put(f.tail + FIRST + 56, P - 8, 2); /* Final entry in a second read */
}

static int read_metadata(void *context, size_t i, uint64_t at, uint8_t *buf, size_t n) {
    sample *x = context;
    assert(i < 3 && n && n <= 32 && at <= x->sizes[i] && n <= x->sizes[i] - at);
    if (++x->calls == x->fail) return -1;
    if (i == 2 && at >= LINK) {
        ++x->start_calls;
        at -= LINK;
        if (!((at >= FIRST && at + n <= FIRST + 58) ||
              (at >= SECOND && at + n <= SECOND + 26))) return 0;
        memcpy(buf, x->tail + at, n);
    } else {
        if (at + n > sizeof x->header[i]) return 0;
        if (i == 0 && at >= CHILD && !((at == CHILD || at == CHILD + 56) && n == 24))
            return 0;
        memcpy(buf, x->header[i] + at, n);
    }
    return 1;
}

static unsigned rejected;

static void reject(mp_cache_v5_status want) {
    memset(&r, 0xa5, sizeof r);
    const mp_cache_v5_status status = mp_cache_v5_inspect(source, &target, &r);
    assert(status == want && !memcmp(&r, &zero, sizeof r));
    ++rejected;
}

static void check_span(uint64_t slide, uint64_t va, uint64_t n, size_t file, uint64_t off) {
    size_t index = 99;
    uint64_t offset = UINT64_MAX;
    assert(mp_cache_v5_locate(&r, slide, va, n, &index, &offset) == (file != 99));
    assert(index == file && offset == (file == 99 ? UINT64_MAX : off));
}

static void accepted(void) {
    build();
    assert(mp_cache_v5_inspect(source, &target, &r) == MP_CACHE_V5_OK);
    assert(r.file_count == 3 && r.row_count == 6 && r.base == BASE);
    assert(r.rows[2].span.file_index == 2 && r.rows[2].flags == 1);
    assert(r.rows[2].slide_offset == LINK + FIRST && r.rows[2].slide_size == 58);
    assert(r.rows[2].page_count == 17 && r.rows[2].pages_with_starts == 2);
    assert(r.rows[3].page_count == 1 && !r.rows[3].pages_with_starts);
    assert(r.rows[3].span.init_prot == 1 && r.rows[3].max_prot == 3);
    assert(f.start_calls == 5);
    for (uint64_t slide = 0; slide <= 4 * P; slide += P) {
        check_span(slide, BASE + slide, P, 0, 0);
        check_span(slide, STUB + slide + 2 * P - 1, 1, 1, 2 * P - 1);
        check_span(slide, START + slide + BIG - 8, 8, 2, BIG - 8);
        check_span(slide, DATA + slide, 17 * P, 2, BIG);
        check_span(slide, VM_LINK + slide + FIRST, 58, 2, LINK + FIRST);
        check_span(slide, BASE + slide + P, 1, 99, 0); /* hole */
        check_span(slide, DATA + slide + 17 * P - 1, 2, 99, 0); /* even if adjacent */
        check_span(slide, VM_LINK + slide + P, 1, 99, 0); /* signature */
        check_span(slide, STUB + slide + 2 * P, 1, 99, 0);
    }
    check_span(1, BASE + 1, 1, 99, 0);
    check_span(5 * P, BASE + 5 * P, 1, 99, 0);
    check_span(0, BASE, 0, 99, 0);
    check_span(P, 0, 1, 99, 0);
    check_span(0, BASE - 1, 1, 99, 0);
    check_span(0, DATA, UINT64_MAX, 99, 0);
    check_span(0, UINT64_MAX, 1, 99, 0);
    /* The builder places the parallel table at header + 56 * count,
     * leaving a gap after the ordinary 32-byte record array. */
    for (size_t i = 0; i < 3; ++i) {
        const size_t bytes = 56u * f.header[i][20];
        memcpy(f.header[i] + MAP + bytes, f.header[i] + TABLE, bytes);
        put(f.header[i] + 312, MAP + bytes, 4);
    }
    f.calls = 0;
    assert(mp_cache_v5_inspect(source, &target, &r) == MP_CACHE_V5_OK);
    assert(r.rows[3].slide_offset == LINK + FIRST + 58);
    const unsigned calls = f.calls;
    for (unsigned i = 1; i <= calls; ++i) {
        f.calls = 0;
        f.fail = i;
        reject(MP_CACHE_V5_READ);
        assert(f.calls == i);
    }
}

static void malformed(void) {
    struct bad { unsigned file, at, n; uint64_t value; mp_cache_v5_status status; };
    static const struct bad bad[] = {
        {0, 0, 1, 0, MP_CACHE_V5_HEADER},
        {0, 16, 4, 456, MP_CACHE_V5_HEADER},
        {1, 20, 4, UINT32_MAX, MP_CACHE_V5_LIMIT},
        {2, 40, 8, UINT64_MAX, MP_CACHE_V5_HEADER},
        {0, 48, 8, 0, MP_CACHE_V5_HEADER},
        {2, 56, 8, 1, MP_CACHE_V5_HEADER},
        {0, 88, 1, 2, MP_CACHE_V5_MEMBER},
        {2, 88, 1, 0, MP_CACHE_V5_MEMBER},
        {2, 88, 1, 1, MP_CACHE_V5_MEMBER},
        {0, CHILD, 1, 3, MP_CACHE_V5_MEMBER},
        {0, CHILD + 16, 8, 0, MP_CACHE_V5_MEMBER},
        {0, CHILD + 72, 8, UINT64_MAX, MP_CACHE_V5_MEMBER},
        {0, 104, 8, 1, MP_CACHE_V5_HEADER},
        {1, 216, 4, 2, MP_CACHE_V5_HEADER},
        {1, 220, 4, 512, MP_CACHE_V5_HEADER},
        {1, 224, 8, BASE, MP_CACHE_V5_MEMBER},
        {0, 224, 8, UINT64_MAX - P + 1, MP_CACHE_V5_RANGE},
        {1, 232, 8, P, MP_CACHE_V5_MEMBER},
        {0, 232, 8, BIG, MP_CACHE_V5_MEMBER},
        {0, 240, 8, UINT64_MAX - P + 1, MP_CACHE_V5_RANGE},
        {2, 240, 8, P, MP_CACHE_V5_MEMBER},
        {0, 312, 4, MAP + 8, MP_CACHE_V5_TABLE},
        {2, 312, 4, P, MP_CACHE_V5_TABLE},
        {1, 316, 4, 0, MP_CACHE_V5_TABLE},
        {0, 392, 4, P - 64, MP_CACHE_V5_TABLE},
        {0, 392, 4, TABLE, MP_CACHE_V5_TABLE},
        {2, 396, 4, 1, MP_CACHE_V5_TABLE},
        {0, 456, 4, 1, MP_CACHE_V5_HEADER},
        {2, 456, 4, 2, MP_CACHE_V5_HEADER},
        {1, 456, 4, 1, MP_CACHE_V5_MEMBER},
        {2, 456, 4, 0, MP_CACHE_V5_MEMBER},
        {2, TABLE + 40, 8, UINT64_MAX, MP_CACHE_V5_LABEL},
        {2, TABLE + 56 + 40, 8, 4, MP_CACHE_V5_LABEL},
        {2, TABLE + 112 + 40, 8, 0, MP_CACHE_V5_LABEL},
        {2, TABLE + 168 + 40, 8, 32, MP_CACHE_V5_LABEL},
        {2, TABLE + 24, 8, LINK + FIRST, MP_CACHE_V5_SLIDE},
        {2, TABLE + 56 + 24, 8, BIG, MP_CACHE_V5_SLIDE},
        {2, TABLE + 56 + 24, 8, LINK + FIRST + 1, MP_CACHE_V5_SLIDE},
        {2, TABLE + 56 + 24, 8, LINK + P - 8, MP_CACHE_V5_SLIDE},
        {2, TABLE + 56 + 32, 8, UINT64_MAX, MP_CACHE_V5_SLIDE},
        {2, TABLE + 56 + 32, 8, 57, MP_CACHE_V5_SLIDE},
        {2, TABLE + 112 + 24, 8, LINK + FIRST + 32, MP_CACHE_V5_SLIDE},
        {3, FIRST, 4, 3, MP_CACHE_V5_SLIDE},
        {3, FIRST + 4, 4, 4096, MP_CACHE_V5_SLIDE},
        {3, FIRST + 8, 4, 16, MP_CACHE_V5_SLIDE},
        {3, FIRST + 8, 4, UINT32_MAX, MP_CACHE_V5_SLIDE},
        {3, FIRST + 16, 8, START, MP_CACHE_V5_SLIDE},
        {3, FIRST + 24, 2, 7, MP_CACHE_V5_SLIDE},
        {3, FIRST + 56, 2, P, MP_CACHE_V5_SLIDE},
        {3, SECOND + 24, 2, 0xfffe, MP_CACHE_V5_SLIDE},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        build();
        const struct bad *b = &bad[i];
        put((b->file == 3 ? f.tail : f.header[b->file]) + b->at, b->value, b->n);
        reject(b->status);
    }
    /* Every one-bit disagreement between the standard and companion rows. */
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned bit = 0; bit < 32 * 8; ++bit) {
            build();
            f.header[2][MAP + 32 * row + bit / 8] ^= (uint8_t)(1u << (bit % 8));
            reject(MP_CACHE_V5_TABLE);
            assert(!f.start_calls);
        }

    build();
    put(f.header[0] + 40, P - 1, 8);
    put(f.header[0] + 48, 129, 8);
    reject(MP_CACHE_V5_HEADER);
    assert(f.calls == 2);
    build();
    header(2, START, 1, BIG);
    reject(MP_CACHE_V5_SLIDE); /* no v5 rows in the entire set */
    build();
    f.sizes[0] = UINT64_MAX;
    reject(MP_CACHE_V5_LIMIT);
    build();
    mapping(2, 1, START, 17 * P, BIG, 3, 3, 1);
    reject(MP_CACHE_V5_RANGE);
    build();
    mapping(2, 1, DATA, 17 * P, BIG + P, 3, 3, 1);
    reject(MP_CACHE_V5_RANGE);
    build();
    mapping(2, 1, DATA, 17 * P, BIG, 7, 7, 1);
    reject(MP_CACHE_V5_LABEL);
    build();
    mapping(2, 1, DATA, 17 * P, BIG, 3, 1, 4 | 64); /* read-only TPRO label */
    assert(mp_cache_v5_inspect(source, &target, &r) == MP_CACHE_V5_OK);
    build();
    /* Both headers agree on this child's new offset but it aliases another. */
    put(f.header[0] + CHILD + 16, DATA - BASE, 8);
    put(f.header[1] + 224, DATA, 8);
    mapping(1, 0, DATA, 2 * P, 0, 5, 5, 8);
    reject(MP_CACHE_V5_RANGE);
    assert(!f.start_calls);
}

static void all_starts(void) {
    build();
    unsigned accepted_count = 0;
    for (unsigned d = 0; d < 65536; ++d) {
        put(f.tail + FIRST + 56, d, 2);
        const mp_cache_v5_status status = mp_cache_v5_inspect(source, &target, &r);
        if (d == 65535 || (d < P && !(d % 8))) {
            assert(status == MP_CACHE_V5_OK);
            assert(r.rows[2].pages_with_starts == (d == 65535 ? 1u : 2u));
            ++accepted_count;
        } else assert(status == MP_CACHE_V5_SLIDE && !r.file_count);
    }
    assert(accepted_count == 2049);
    puts("cache v5: checked all 65,536 page-start values");
}

int main(int argc, char **argv) {
    mp_cache_v5_source s = {&f, read_metadata, f.sizes, 3};
    source = &s;
    assert(mp_cache_v5_inspect(NULL, &target, &r) == MP_CACHE_V5_ARGUMENT);
    assert(mp_cache_v5_inspect(source, NULL, &r) == MP_CACHE_V5_ARGUMENT);
    assert(mp_cache_v5_inspect(source, &target, NULL) == MP_CACHE_V5_ARGUMENT);
    s.count = 1;
    reject(MP_CACHE_V5_LIMIT);
    s.count = 129;
    reject(MP_CACHE_V5_LIMIT);
    s.count = 3;
    accepted();
    malformed();
    if (argc == 2 && !strcmp(argv[1], "--all-starts")) all_starts();
    printf("cache v5: sparse arm64e metadata, 64-bit lookup, %u rejection controls passed\n", rejected);
    return 0;
}
