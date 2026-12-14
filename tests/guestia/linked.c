/* Independent second run of the original linked call7 fixture. No PC,
 * register-pair or slot-order dispatch in the IA adapter. */
#include "test.h"
#include "bootloader/mp_bootloader.h"
#include "darwinabi/mp_darwin.h"
#include "image/mp_image.h"
#include "tests/selfrebase7/vectors.h"
#include "fixture.h"

enum { PAGE = 16384 };
static uint8_t mem[sizeof original];
static const mp_reloc12_plan manifest = {.count = 2, .records = {
    {2 * PAGE, TEXT, 0x1234, 1, 1, MP_R12_IA},
    {3 * PAGE, TEXT, 0x1234, 1, 1, MP_R12_IA}
}};

typedef struct {
    uint64_t base;
    unsigned reads, writes, fetches, sealed;
} trace;

static int meta(void *ctx, uint64_t off, void *dst, size_t n) {
    (void)ctx;
    if (off > sizeof original || n > sizeof original - off) return 0;
    memcpy(dst, original + off, n);
    return 1;
}

static int code(void *ctx, uint64_t addr, uint8_t *out, size_t n) {
    uint64_t off = addr - ((trace *)ctx)->base;
    if (n != 4 || off < TEXT || off > END - 4) return 0;
    memcpy(out, mem + off, n);
    return 1;
}

static int fetch(void *ctx, uint64_t addr, uint8_t *out, size_t n) {
    ++((trace *)ctx)->fetches;
    return code(ctx, addr, out, n);
}

static int slot(uint64_t off, size_t n) {
    return n == 8 && off >= PAGE && off <= 5 * PAGE && !(off % PAGE);
}

static int load(void *ctx, uint64_t addr, uint8_t *out, size_t n) {
    trace *t = ctx;
    uint64_t off = addr - t->base;
    if (!n || n > 16 || (off > TEXT - n && !slot(off, n) &&
        !(off >= 7 * PAGE && off <= 7 * PAGE + 176 - n))) return 0;
    memcpy(out, mem + off, n);
    ++t->reads;
    return 1;
}

static int store(void *ctx, uint64_t addr, uint8_t *in, size_t n) {
    trace *t = ctx;
    uint64_t off = addr - t->base;
    if (t->sealed || !slot(off, n)) return 0;
    memcpy(mem + off, in, n);
    ++t->writes;
    return 1;
}

static void check_data(unsigned v) {
    for (unsigned i = 1; i <= 5; ++i) {
        uint64_t result = i == 2 || i == 3 ? vectors[v].ia[i - 2] : vectors[v].base + TEXT;
        CHECK(read64(mem + i * PAGE) == result);
    }
    for (size_t i = 0; i < sizeof mem; ++i)
        if (!slot(i - i % 8, 8)) CHECK(mem[i] == original[i]);
}

static void run(unsigned v) {
    mp_bl_report r;
    mp_bl_chain_counts counts;
    mp_image image;
    trace t = {.base = vectors[v].base};
    CHECK(!mp_image_open(&image, original, sizeof original, t.base));
    CHECK(!mp_image_open_bootstrap(&image, original, sizeof original, t.base));
    CHECK(mp_bootloader_profile(meta, NULL, sizeof original, &r) && r.count == 1);
    const mp_bl_slice *s = &r.slices[0];
    CHECK(s->entry_in_text && s->pc == ENTRY && !s->base && s->segment_count == 7 &&
          !s->arm64e_issues && s->arm64e_starts == 5 && s->fixups_size == 176 &&
          s->fixups_offset == 7 * PAGE && s->segments[1].role == MP_BL_CONST &&
          s->segments[1].flags == 16 && s->segments[1].vmaddr == PAGE &&
          s->segments[1].vmsize == PAGE && (s->blockers & MP_BL_ARM64E));
    CHECK(mp_bootloader_count_arm64e(original, sizeof original, &counts));
    CHECK(counts.pages == 5 && counts.plain == 3 && counts.authenticated == 2 && !counts.tagged);
    const mp_bl_segment *a = &s->segments[2];
    CHECK(a->role == MP_BL_AUTH_CONST && a->fileoff == 2 * PAGE &&
          a->vmaddr == a->fileoff && a->filesize == 2 * PAGE && a->vmsize == a->filesize &&
          a->page_count == 2);
    memcpy(mem, original, sizeof mem);
    mp_cpu c = {.pc = t.base + s->pc, .sp = 0x7fff8010};
    mp_ia_spec spec = {
        .raw = { .base = t.base, .text_offset = TEXT, .text_size = END - TEXT,
             .data_offset = a->vmaddr, .encoded = original + a->fileoff,
             .data_size = a->filesize, .imports = s->imports, .pointer_format = a->pointer_format,
             .page_size = a->page_size, .page_count = a->page_count,
             .page_start = {a->page_start[0], a->page_start[1]} },
        .expected = &manifest, .guest_key = test_key, .text = original + TEXT,
        .text_size = END - TEXT, .live = mem + a->fileoff, .live_size = a->filesize,
        .fetch = fetch, .read = load, .write = store, .context = &t
    };
    mp_ia_gate g;
    CHECK(mp_ia_begin(&g, &c, &spec));
    for (unsigned step = 0; step < 2048; ++step) {
        mp_cpu_stop stop = mp_ia_step(&g);
        CHECK(t.fetches == step + 1 && c.sp == 0x7fff8010 && !c.x[30]);
        if (stop == MP_CPU_LIMIT) continue;
        if (stop == MP_CPU_SVC) {
            mp_darwin_trap trap;
            CHECK(!t.sealed && t.writes == 5 && g.stores == 2 && g.signs == 2 && !g.branches);
            CHECK(mp_darwin_decode(&c, stop, code, &t, &trap) && trap.kind == MP_DARWIN_BSD &&
                  trap.raw_x16 == 74 && c.x[0] == t.base + PAGE && c.x[1] == PAGE &&
                  c.x[2] == MP_IMAGE_R);
            check_data(v);
            t.sealed = 1; /* narrow external mapper: close all five fixture slots */
            c.x[0] = c.x[1] = 0;
            c.nzcv &= ~UINT32_C(0x20000000);
            CHECK(mp_ia_after_protection(&g));
            continue;
        }
        CHECK(stop == MP_CPU_EXIT && c.x[0] == 42 && g.branches == 1 && t.sealed &&
              t.fetches == 836 && t.reads == 96 && t.writes == 5);
        check_data(v);
        return;
    }
    CHECK(0);
}

int main(void) {
    run(0);
    run(1);
    puts("guestia: linked call7 x2: 836 fetches, 96 reads, 5 stores, 2 PACIA, 1 BRAA, RET42");
    return 0;
}
