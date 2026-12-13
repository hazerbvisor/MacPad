#include "mp_link.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "chained line %d: %s\n", __LINE__, #test); exit(1); \
} } while (0)
#define BIND (UINT64_C(1) << 63)
#define NEXT(n) ((uint64_t)(n) << 51)

static void put(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* One import, two rebases, nonzero preferred base and nonzero slide. */
typedef struct {
    mp_image app, lib;
    uint8_t a[128], b[128], got[16], data[1032], text[1024];
} sample;

static void metadata(uint8_t *p, unsigned segments, unsigned ptr, unsigned format) {
    const unsigned info = segments == 1 ? 40 : 48;
    const unsigned count = segments == 1 ? 1 : 0;
    const unsigned width = format == 1 ? 4 : format == 2 ? 8 : 16;
    put(p + 4, 32, 4);
    put(p + 8, info + 24, 4);
    put(p + 12, info + 24 + count * width, 4);
    put(p + 16, count, 4);
    put(p + 20, format, 4);
    put(p + 32, segments, 4);
    put(p + 32 + segments * 4, info - 32, 4);
    put(p + info, 24, 4);
    put(p + info + 4, 16384, 2);
    put(p + info + 6, ptr, 2);
    put(p + info + 8, 0x4000, 8);
    put(p + info + 20, 1, 2);
    if (count) {
        put(p + info + 24, 1, 4);
        memcpy(p + info + 24 + width, "_f", 3);
    }
}

static void setup(sample *s, unsigned ptr, unsigned format) {
    memset(s, 0, sizeof *s);
    const uint8_t trie[] = {0,1,'_','f',0,6,3,0,0xa0,2,0}; /* _f at +0x120 */
    memcpy(s->a + 96, trie, sizeof trie);
    memcpy(s->b + 96, trie, sizeof trie);
    metadata(s->a, 1, ptr, format);
    metadata(s->b, 2, ptr, 1);
    s->app = (mp_image){
        .file = s->a, .size = sizeof s->a, .filetype = MP_IMAGE_EXECUTE,
        .dependency_count = 1, .dependencies = {"probe"}, .base = 0x1000000,
        .segment_count = 1, .segments = {{.vmaddr = 0x1004000, .vmsize = sizeof s->got,
            .filesize = sizeof s->got, .initprot = 3, .maxprot = 3, .bytes = s->got}},
        .got_addr = 0x1004000, .got_size = 8, .exports = {96, sizeof trie},
        .chained = {0, format == 1 ? 72u : format == 2 ? 80u : 88u}
    };
    s->lib = (mp_image){
        .file = s->b, .size = sizeof s->b, .filetype = MP_IMAGE_DYLIB, .install_name = "probe",
        .base = 0x103000, .slide = 0x3000, .segment_count = 2,
        .segments = {{.vmaddr = 0x103000, .vmsize = sizeof s->text,
            .filesize = sizeof s->text, .initprot = 5, .maxprot = 5, .bytes = s->text},
            {.vmaddr = 0x107000, .vmsize = sizeof s->data, .filesize = sizeof s->data,
            .initprot = 3, .maxprot = 3, .bytes = s->data}},
        .data_addr = 0x107000, .data_size = sizeof s->data,
        .text_addr = 0x103100, .text_size = 0x100, .exports = {96, sizeof trie},
        .chained = {0, 72}
    };
    put(s->got, BIND, 8);
    const uint64_t base = ptr == 2 ? 0x100000 : 0;
    put(s->data, NEXT(2) | (base + 0x4008), 8);
    put(s->data + 8, base + 0x120, 8);
}

static void reject(sample *s) {
    uint8_t before[sizeof *s];
    memcpy(before, s, sizeof before);
    char error[100];
    CHECK(!mp_link_pair(&s->app, &s->lib, error, sizeof error) && error[0]);
    CHECK(!memcmp(s, before, sizeof before)); /* No changes in either image. */
}

static void check_addends(void) {
    for (unsigned format = 1; format <= 3; ++format) {
        for (unsigned ptr = 2; ptr <= 6; ptr += 4) {
            sample s;
            setup(&s, ptr, format);
            if (format == 1) put(s.got, BIND | (UINT64_C(128) << 24), 8);
            if (format == 2) put(s.a + 68, UINT32_MAX - 3, 4);
            if (format == 3) put(s.a + 72, UINT64_MAX - 7, 8);
            CHECK(mp_link_pair(&s.app, &s.lib, NULL, 0));
            CHECK(s.app.linked && s.lib.linked);
            CHECK(get(s.got) == (format == 1 ? 0x1031a0u : format == 2 ? 0x10311cu : 0x103118u));
            CHECK(get(s.data) == 0x107008 && get(s.data + 8) == 0x103120);
            reject(&s); /* Applying a successful plan a second time is invalid. */
        }
    }

    sample s;
    setup(&s, 2, 2);
    put(s.a + 68, 4, 4);
    put(s.got, BIND | (UINT64_C(4) << 24), 8);
    reject(&s); /* ambiguous double addend */
    put(s.got, BIND, 8);
    put(s.a + 68, UINT32_MAX - 35, 4);
    reject(&s); /* __TEXT segment, but before __text */
    setup(&s, 2, 3);
    put(s.a + 72, UINT64_C(1) << 63, 8);
    reject(&s);
    put(s.a + 72, INT64_MAX, 8);
    reject(&s);
    put(s.a + 72, 0, 8);
    put(s.a + 64, 0x20001, 4);
    reject(&s); /* reserved flags */
}

static void malformed(void) {
    sample s;
    for (uint32_t i = 0; i < 71; ++i) {
        setup(&s, 2, 1);
        s.app.chained.size = i;
        reject(&s);
    }
    for (uint32_t i = 0; i < 72; ++i) {
        setup(&s, 2, 1);
        s.lib.chained.size = i;
        reject(&s);
    }
    /* Header, starts array, segment record, import and symbol corruption. */
    const unsigned changes[][2] = {
        {0,1},{4,24},{8,60},{12,67},{16,129},{20,0},{24,1},{28,1},{32,2},{36,4},
        {40,16},{45,32},{46,12},{49,80},{56,1},{60,2},{62,4},{62,8},{63,128},
        {64,2},{65,1},{65,2},{68,'x'},{69,'g'},{70,'x'},{71,1}
    };
    for (size_t i = 0; i < sizeof changes / sizeof *changes; ++i) {
        setup(&s, 2, 1);
        s.a[changes[i][0]] = (uint8_t)changes[i][1];
        reject(&s);
    }
    const uint64_t bad[] = {0, BIND | 1, BIND | NEXT(1), BIND | NEXT(4095),
                            BIND | (UINT64_C(1) << 32), BIND | (UINT64_C(1) << 24)};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        setup(&s, 2, 1);
        put(s.got, bad[i], 8);
        reject(&s);
    }
    setup(&s, 2, 1);
    put(s.data + 8, 0x100000, 8);
    reject(&s); /* Header is readable but is not code or data. */
    put(s.data + 8, UINT64_C(1) << 36 | 0x100120, 8);
    reject(&s);
    put(s.data + 8, UINT64_C(1) << 44 | 0x100120, 8);
    reject(&s);
    setup(&s, 2, 1);
    s.app.sealed = 1; reject(&s);
    s.app.sealed = 0; s.lib.linked = 1; reject(&s);
    s.lib.linked = 0; s.app.segments[0].maxprot = 1; reject(&s);
    s.app.segments[0].maxprot = 3; s.app.segments[0].filesize = 7; reject(&s);
    s.app.segments[0].filesize = 8; s.app.bind.size = 1; reject(&s);
    s.app.bind.size = 0; s.app.chained.offset = UINT32_MAX; reject(&s);
}

static void plan_capacity(void) {
    sample s;
    setup(&s, 2, 1);
    for (unsigned i = 0; i < 128; ++i)
        put(s.data + i * 8, 0x100120 | (i < 127 ? NEXT(2) : 0), 8);
    reject(&s); /* 128 rebases plus one bind, late failure still atomic. */
    put(s.data + 126 * 8, 0x100120, 8);
    CHECK(mp_link_pair(&s.app, &s.lib, NULL, 0));
    CHECK(get(s.data + 126 * 8) == 0x103120 && get(s.got) == 0x103120);
}

int main(void) {
    check_addends();
    malformed();
    plan_capacity();
    puts("linking: chained imports, signed addends, rebases, exact bounds and atomic rejection passed");
    return 0;
}
