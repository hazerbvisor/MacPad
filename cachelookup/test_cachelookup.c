#include "mp_cachelookup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #e); exit(1); \
} } while (0)
#define BASE UINT64_C(0x180000000)
#define FIRST (BASE + 7 * PAGE + 256)
#define SECOND (BASE + 2 * PAGE + 1024)
enum { PAGE = 4096, SIZE = PAGE * 2, MAP = 552, RX = MAP + 32, SUB = 640,
       TABLE = 704, PATH_A = 768, PATH_B = 820, OFFSET_A = PAGE + 256,
       OFFSET_B = PAGE + 1024, SEG = 32, UUID = SEG + 72, ID = UUID + 24 };
static const char a[] = "/mp/libA.dylib", b[] = "/mp/libB.dylib";
static const mp_cachemeta_target cache = {{1}, MP_CACHEMETA_ARM64, 2, 1};

static void put(uint8_t *p, uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static void member(uint8_t *p, int child) {
    memcpy(p, "dyld_v1   arm64", 16);
    put(p + 16, MAP, 4);
    put(p + 20, 2, 4);
    p[88] = child ? 2 : 1;
    p[104] = 2;
    p[216] = 1;
    put(p + 224, BASE, 8);
    put(p + 232, 8 * PAGE, 8);
    p[456] = 1;
    put(p + MAP, BASE + (child ? 4 : 0) * PAGE, 8);
    put(p + MAP + 8, PAGE, 8);
    p[MAP + 24] = p[MAP + 28] = 1;
    put(p + RX, BASE + (child ? 7 : 2) * PAGE, 8);
    put(p + RX + 8, PAGE, 8);
    put(p + RX + 16, PAGE, 8);
    p[RX + 24] = p[RX + 28] = 5;
}

static void image(uint8_t *h, uint64_t addr, size_t offset, const char *path, uint8_t uuid) {
    const size_t n = strlen(path) + 1, id_size = (24 + n + 7) & ~(size_t)7;
    memset(h, 0, 512);
    put(h, 0xfeedfacf, 4);
    put(h + 4, 0x0100000c, 4);
    h[12] = 6;
    h[16] = 3;
    put(h + 20, 72 + 24 + id_size, 4);
    put(h + 24, 0x80000000, 4);
    h[SEG] = 0x19;
    h[SEG + 4] = 72;
    memcpy(h + SEG + 8, "__TEXT", 6);
    put(h + SEG + 24, addr, 8);
    put(h + SEG + 32, 512, 8);
    put(h + SEG + 40, offset, 8);
    put(h + SEG + 48, 512, 8);
    h[SEG + 56] = h[SEG + 60] = 5;
    h[UUID] = 0x1b;
    h[UUID + 4] = 24;
    h[UUID + 8] = uuid;
    h[ID] = 0x0d;
    put(h + ID + 4, id_size, 4);
    h[ID + 8] = 24;
    memcpy(h + ID + 24, path, n);
}

static void fail(const mp_cachemeta_file files[2], const char *name, size_t n,
                 mp_cachelookup_status status) {
    mp_cachelookup_result out;
    memset(&out, 0xa5, sizeof out);
    CHECK(mp_cachelookup_find(files, 2, &cache, name, n, &out) == status);
    CHECK(!out.file_index && !out.image_index && !out.header_address && !out.header_offset);
    for (size_t i = 0; i < 16; ++i) CHECK(!out.uuid[i]);
}

int main(void) {
    uint8_t data[1 + 2 * SIZE] = {0}, before[sizeof data];
    uint8_t *p = data + 1, *q = p + SIZE, *one = q + OFFSET_A, *two = p + OFFSET_B;
    mp_cachemeta_file files[] = {{p, SIZE}, {q, SIZE}};
    member(p, 0);
    member(q, 1);
    put(p + 392, SUB, 4);
    p[396] = 1;
    p[SUB] = 2;
    put(p + SUB + 16, 4 * PAGE, 8);
    memcpy(p + SUB + 24, ".01", 4);
    put(p + 448, TABLE, 4);
    p[452] = 2;
    put(p + TABLE, FIRST, 8);
    put(p + TABLE + 24, PATH_A, 4);
    put(p + TABLE + 32, SECOND, 8);
    put(p + TABLE + 56, PATH_B, 4);
    memcpy(p + PATH_A, a, sizeof a);
    memcpy(p + PATH_B, b, sizeof b);
    image(one, FIRST, OFFSET_A, a, 3);
    image(two, SECOND, OFFSET_B, b, 4);
    memcpy(before, data, sizeof data);

    mp_cachelookup_result out;
    CHECK(mp_cachelookup_find(files, 2, &cache, a, sizeof a - 1, &out) == MP_CACHELOOKUP_OK);
    CHECK(out.file_index == 1 && out.image_index == 0 && out.header_address == FIRST &&
          out.header_offset == OFFSET_A && out.uuid[0] == 3);
    CHECK(mp_cachelookup_find(files, 2, &cache, b, sizeof b - 1, &out) == MP_CACHELOOKUP_OK);
    CHECK(out.file_index == 0 && out.image_index == 1 && out.header_address == SECOND &&
          out.header_offset == OFFSET_B && out.uuid[0] == 4);
    CHECK(!memcmp(data, before, sizeof data));
    two[UUID + 8] = 99;
    CHECK(out.uuid[0] == 4);
    memcpy(data, before, sizeof data);
    CHECK(mp_cachelookup_find(files, 2, &cache, a, 1, NULL) == MP_CACHELOOKUP_ARGUMENT);
    CHECK(mp_cachelookup_find(files, 1, &cache, a, sizeof a - 1, &out) == MP_CACHELOOKUP_CACHE);
    fail(files, NULL, 4, MP_CACHELOOKUP_ARGUMENT);
    fail(files, a, sizeof a, MP_CACHELOOKUP_ARGUMENT);
    fail(files, "/../file", 8, MP_CACHELOOKUP_ARGUMENT);
    fail(files, "/", 1, MP_CACHELOOKUP_ARGUMENT);
    fail(files, a, sizeof a - 2, MP_CACHELOOKUP_NOT_FOUND);
    fail(files, "/MP/libA.dylib", sizeof a - 1, MP_CACHELOOKUP_NOT_FOUND);

    const struct {
        uint8_t *p;
        size_t width;
        uint64_t value;
        mp_cachelookup_status status;
    } bad[] = {
        {q + 88, 1, 9, MP_CACHELOOKUP_CACHE},
        {p + MAP + 24, 8, UINT64_C(0x500000005), MP_CACHELOOKUP_CACHE},
        {p + 24, 4, TABLE, MP_CACHELOOKUP_TABLE},
        {q + 448, 4, TABLE, MP_CACHELOOKUP_TABLE},
        {p + 448, 4, SUB, MP_CACHELOOKUP_TABLE},
        {p + 448, 4, TABLE + 1, MP_CACHELOOKUP_TABLE},
        {p + 448, 4, PAGE - 32, MP_CACHELOOKUP_TABLE},
        {p + 448, 4, UINT32_MAX - 7, MP_CACHELOOKUP_TABLE},
        {p + 452, 4, UINT32_MAX, MP_CACHELOOKUP_TABLE},
        {p + 452, 4, 0, MP_CACHELOOKUP_TABLE},
        {p + TABLE + 28, 4, 1, MP_CACHELOOKUP_TABLE},
        {p + TABLE + 24, 4, SUB, MP_CACHELOOKUP_PATH},
        {p + TABLE + 24, 4, TABLE + 63, MP_CACHELOOKUP_PATH},
        {p + TABLE + 24, 4, UINT32_MAX, MP_CACHELOOKUP_PATH},
        {p + TABLE + 24, 4, PAGE + 4, MP_CACHELOOKUP_PATH},
        {p + PATH_A + 1, 1, '/', MP_CACHELOOKUP_PATH},
        {p + TABLE, 8, BASE + PAGE, MP_CACHELOOKUP_IMAGE},
        {p + TABLE, 8, BASE + TABLE, MP_CACHELOOKUP_IMAGE},
        {p + TABLE, 8, UINT64_MAX - 7, MP_CACHELOOKUP_IMAGE},
        {p + TABLE, 8, FIRST + 1, MP_CACHELOOKUP_IMAGE},
        {q + RX + 28, 4, 1, MP_CACHELOOKUP_IMAGE},
        {q + RX + 8, 8, 256 + 31, MP_CACHELOOKUP_IMAGE},
        {q + RX + 8, 8, 256 + 167, MP_CACHELOOKUP_IMAGE},
        {one + 4, 4, 0x01000007, MP_CACHELOOKUP_IMAGE},
        {one + 8, 4, 0x80000002, MP_CACHELOOKUP_IMAGE},
        {one + 12, 4, 7, MP_CACHELOOKUP_IMAGE},
        {one + 20, 4, UINT32_MAX, MP_CACHELOOKUP_IMAGE},
        {one + SEG + 24, 8, SECOND, MP_CACHELOOKUP_IMAGE},
        {one + SEG + 40, 8, FIRST - BASE, MP_CACHELOOKUP_IMAGE},
        {one + SEG + 60, 4, 3, MP_CACHELOOKUP_IMAGE},
        {one + UUID + 8, 1, 0, MP_CACHELOOKUP_IMAGE},
        {one + ID + 4, 4, UINT32_MAX, MP_CACHELOOKUP_IMAGE},
        {one + ID + 8, 4, 0, MP_CACHELOOKUP_IMAGE},
        {one + ID + 23 + sizeof a, 1, 1, MP_CACHELOOKUP_IMAGE},
        {two + ID + 25, 1, 'X', MP_CACHELOOKUP_IMAGE}, /* Corrupt non-match. */
        {two + UUID + 8, 1, 3, MP_CACHELOOKUP_OVERLAP}
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        put(bad[i].p, bad[i].value, bad[i].width);
        fail(files, a, sizeof a - 1, bad[i].status);
        memcpy(data, before, sizeof data);
    }

    put(p + TABLE + 56, PATH_A + 3, 4);
    image(two, SECOND, OFFSET_B, a + 3, 4);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_OVERLAP);
    memcpy(data, before, sizeof data);
    memcpy(p + PATH_B, a, sizeof a);
    image(two, SECOND, OFFSET_B, a, 4);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_OVERLAP);
    memcpy(data, before, sizeof data);
    put(p + TABLE + 32, FIRST + 256, 8);
    image(one + 256, FIRST + 256, OFFSET_A + 256, b, 4);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_OVERLAP);
    memcpy(data, before, sizeof data);
    put(p + 120, FIRST, 8);
    put(p + 128, FIRST + 256, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_OVERLAP);
    memcpy(data, before, sizeof data);
    put(p + TABLE + 24, PAGE - 1, 4);
    p[PAGE - 1] = '/';
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_PATH);
    memcpy(data, before, sizeof data);
    put(p + 448, 0, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_NOT_FOUND);
    memcpy(data, before, sizeof data);

    char longest[MP_CACHELOOKUP_NAME + 1];
    memset(longest, 'x', sizeof longest);
    longest[0] = '/';
    longest[sizeof longest - 1] = 0;
    memcpy(p + PATH_B, longest, sizeof longest);
    image(two, SECOND, OFFSET_B, longest, 4);
    CHECK(mp_cachelookup_find(files, 2, &cache, longest, sizeof longest - 1, &out) ==
          MP_CACHELOOKUP_OK);
    p[PATH_B + sizeof longest - 1] = 'x';
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_PATH);
    memcpy(data, before, sizeof data);
    /* The main header supplies an unslid address; bytes can live in another
     * member. Root -> "/mp/lib" -> "A.dylib"/"B.dylib" -> row 0/1. */
    enum { TRIE = 1280 };
    static const uint8_t trie[] = {
        0, 1, '/', 'm', 'p', '/', 'l', 'i', 'b', 0, 11,
        0, 2, 'A', '.', 'd', 'y', 'l', 'i', 'b', 0, 31,
              'B', '.', 'd', 'y', 'l', 'i', 'b', 0, 34,
        1, 0, 0, 1, 1, 0
    };
    uint8_t *t = q + TRIE;
    put(p + 264, BASE + TRIE, 8);
    put(p + 272, sizeof trie, 8);
    memcpy(p + TRIE, trie, sizeof trie);
    CHECK(mp_cachelookup_find(files, 2, &cache, a, sizeof a - 1, &out) == MP_CACHELOOKUP_OK);
    memset(p + TRIE, 0, sizeof trie);
    put(p + 264, BASE + 4 * PAGE + TRIE, 8);
    memcpy(t, trie, sizeof trie);
    CHECK(mp_cachelookup_find(files, 2, &cache, b, sizeof b - 1, &out) == MP_CACHELOOKUP_OK);
    CHECK(out.file_index == 0 && out.image_index == 1 && out.header_address == SECOND);
    fail(files, "/missing", 8, MP_CACHELOOKUP_NOT_FOUND);

    for (size_t i = 0; i < sizeof trie; ++i) {
        /* Every single-bit change in this canonical fixture is invalid. */
        for (unsigned bit = 0; bit < 8; ++bit) {
            t[i] ^= (uint8_t)(1u << bit);
            fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
            t[i] ^= (uint8_t)(1u << bit);
        }
        put(p + 272, i, 8);
        fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
        put(p + 272, sizeof trie, 8);
    }
    const uint64_t wrong_addr[] = {0, TRIE, BASE + TABLE, BASE + PATH_B,
        BASE + 4 * PAGE + MAP, BASE + 5 * PAGE - 1, FIRST, UINT64_MAX};
    for (size_t i = 0; i < sizeof wrong_addr / sizeof *wrong_addr; ++i) {
        put(p + 264, wrong_addr[i], 8);
        fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    }
    put(p + 264, BASE + 4 * PAGE + TRIE, 8);
    put(p + 272, UINT64_MAX, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    put(p + 272, sizeof trie + 1, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    put(p + 272, sizeof trie, 8);
    put(q + 264, BASE + 4 * PAGE + TRIE, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    put(q + 264, 0, 8);
    t[30] = 11; /* Cycle on the non-requested path, no table fallback. */
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    t[30] = 31; /* Shared leaf. */
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    t[30] = 34;
    t[35] = 0;
    fail(files, "/missing", 8, MP_CACHELOOKUP_TRIE);
    t[35] = 1;
    put(p + 448, 0, 8);
    fail(files, a, sizeof a - 1, MP_CACHELOOKUP_TRIE);
    memcpy(data, before, sizeof data);

    /* A 255-byte key needs a two-byte ULEB child offset to reach node 260. */
    p[452] = 1;
    memcpy(p + PATH_A, longest, sizeof longest);
    image(one, FIRST, OFFSET_A, longest, 3);
    put(p + 264, BASE + 4 * PAGE + TRIE, 8);
    put(p + 272, 263, 8);
    t[1] = 1;
    memcpy(t + 2, longest, sizeof longest);
    t[258] = 0x84;
    t[259] = 2;
    t[260] = 1;
    CHECK(mp_cachelookup_find(files, 2, &cache, longest, sizeof longest - 1, &out) ==
          MP_CACHELOOKUP_OK);
    t[259] = 0;
    fail(files, longest, sizeof longest - 1, MP_CACHELOOKUP_TRIE);
    t[259] = 0x82;
    fail(files, longest, sizeof longest - 1, MP_CACHELOOKUP_TRIE);
    memcpy(data, before, sizeof data);

    /* Full 32-bit row set, two RX members, two-byte offsets to 32 leaves. */
    static const char keys[] = "0123456789abcdefghijklmnopqrstuv";
    enum { N = 32, LEAVES = 7 + 4 * N, BYTES = LEAVES + 3 * N };
    memset(p + TABLE, 0, PAGE - TABLE);
    p[452] = N;
    put(p + 264, BASE + 4 * PAGE + TRIE, 8);
    put(p + 272, BYTES, 8);
    t[1] = 1; t[2] = '/'; t[4] = 5; t[6] = N;
    for (size_t i = 0; i < N; ++i) {
        const size_t leaf = LEAVES + 3 * i, path = TABLE + 32 * N + 3 * i;
        const size_t delta = (i % 16) * 192;
        const uint64_t addr = BASE + (i < 16 ? 2 : 7) * PAGE + delta;
        uint8_t *h = (i < 16 ? p : q) + PAGE + delta;
        char key[] = {'/', keys[i], 0};
        memcpy(p + path, key, 3);
        put(p + TABLE + 32 * i, addr, 8);
        put(p + TABLE + 32 * i + 24, path, 4);
        image(h, addr, PAGE + delta, key, (uint8_t)(i + 3));
        put(h + SEG + 32, 192, 8);
        put(h + SEG + 48, 192, 8);
        t[7 + 4 * i] = (uint8_t)keys[i];
        t[9 + 4 * i] = (uint8_t)(128 | leaf);
        t[10 + 4 * i] = 1;
        t[leaf] = 1; t[leaf + 1] = (uint8_t)i;
    }
    CHECK(mp_cachelookup_find(files, 2, &cache, "/v", 2, &out) == MP_CACHELOOKUP_OK);
    CHECK(out.image_index == 31 && out.file_index == 1);
    t[BYTES - 2] = N;
    fail(files, "/0", 2, MP_CACHELOOKUP_TRIE);
    memcpy(data, before, sizeof data);
    for (size_t i = 0; i < 2; ++i) {
        for (size_t n = 0; n < SIZE; ++n) {
            files[i].size = n;
            fail(files, a, sizeof a - 1, MP_CACHELOOKUP_CACHE);
        }
        files[i].size = SIZE;
    }
    puts("cachelookup: exact split-image lookup, trie agreement, provenance, overlap and 16384 truncations passed");
    return 0;
}
