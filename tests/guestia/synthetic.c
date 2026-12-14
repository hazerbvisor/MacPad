/* Source-only microprograms vary PC, target, slot, key and every GPR.
 * The synthetic SVC boundary models only the trusted owner handoff. */
#include "test.h"

typedef struct {
    mp_ia_gate g;
    mp_ia_spec map;
    mp_reloc12_plan manifest;
    mp_cpu c;
    uint8_t code[64], encoded[64], data[64];
    unsigned p, mod, r, pos, target, slot, closed, fetches, reads, writes;
    int drop, corrupt_read, corrupt_fetch;
} example;

static void put(uint8_t *p, uint64_t value, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(value >> (8 * i));
}

static int fetch(void *ctx, uint64_t a, uint8_t *buf, size_t n) {
    example *e = ctx;
    uint64_t off = a - e->map.raw.base - e->map.raw.text_offset;
    if (n != 4 || off > sizeof e->code - n) return 0;
    ++e->fetches;
    memcpy(buf, e->code + off, n);
    if (e->corrupt_fetch) buf[0] ^= 1;
    return 1;
}

static int read_data(void *ctx, uint64_t a, uint8_t *buf, size_t n) {
    example *e = ctx;
    if (n != 8 || a != e->map.raw.base + e->map.raw.data_offset + e->slot) return 0;
    memcpy(buf, e->data + e->slot, n);
    if (e->corrupt_read) buf[0] ^= 1;
    ++e->reads;
    return 1;
}

static int write_data(void *ctx, uint64_t a, uint8_t *buf, size_t n) {
    example *e = ctx;
    if (e->closed || e->drop || n != 8 ||
        a != e->map.raw.base + e->map.raw.data_offset + e->slot) return 0;
    memcpy(e->data + e->slot, buf, n);
    ++e->writes;
    return 1;
}

static void op(example *e, unsigned i, uint32_t w) {
    put(e->code + e->pos + 4 * i, w, 4);
}

static void setup(example *e, unsigned k) {
    *e = (example){.p = k, .mod = (k + 1) % 31, .r = (k + 4) % 31,
                   .pos = 4 * (k % 3), .target = 48 + 4 * (k % 4), .slot = 8 + 8 * (k % 6)};
    unsigned b = (k + 2) % 31, s = (k + 3) % 31, tmp = (k + 5) % 31;
    unsigned ret = (k + 6) % 31, addr = (k + 7) % 31;
    const uint64_t base = UINT64_C(0x102000000) + k * UINT64_C(0x104000);
    const uint64_t text = 0x200 + 12 * k, data = (4 + k % 8) * 0x4000;
    const uint16_t div = (uint16_t)(k * 1853);
    e->manifest.count = 1;
    e->manifest.records[0] = (mp_reloc12_record){data + e->slot, text + e->target,
                                                div, 1, 1, MP_R12_IA};
    put(e->encoded + e->slot, UINT64_C(0x8001000000000000) |
        ((uint64_t)div << 32) | (text + e->target), 8);
    memcpy(e->data, e->encoded, sizeof e->data);
    e->map = (mp_ia_spec){
        .raw = { .base = base, .text_offset = text, .text_size = sizeof e->code,
                 .data_offset = data, .encoded = e->encoded, .data_size = sizeof e->encoded,
                 .pointer_format = 12, .page_size = 0x4000, .page_count = 1,
                 .page_start = {(uint16_t)e->slot} },
        .expected = &e->manifest, .guest_key = test_key, .text = e->code,
        .text_size = sizeof e->code, .live = e->data, .live_size = sizeof e->data,
        .fetch = fetch, .read = read_data, .write = write_data, .context = e
    };
    e->map.guest_key.key_lo ^= k;
    e->c.pc = base + text + e->pos;
    e->c.x[b] = base;
    e->c.x[addr] = base + data + e->slot;
    e->c.x[s] = e->c.x[addr] - 8;
    e->c.x[e->mod] = e->c.x[addr] | ((uint64_t)div << 48);
    e->c.nzcv = 0xa0000000u;
    op(e, 0, 0xf9400400u | s << 5 | e->r);           /* LDR raw, [s,#8] */
    op(e, 1, 0x8b204000u | e->r << 16 | b << 5 | k); /* ADD p, b, raw, UXTW */
    op(e, 2, 0xdac10000u | e->mod << 5 | k);         /* PACIA p, mod */
    op(e, 3, 0xaa0003e0u | k << 16 | tmp);           /* MOV tmp, p */
    op(e, 4, 0xf9000400u | s << 5 | tmp);            /* STR tmp, [s,#8] */
    op(e, 5, 0xd4001001u);                           /* SVC #0x80 */
    op(e, 6, 0xf9400400u | s << 5 | k);              /* LDR p, [s,#8] */
    op(e, 7, 0xaa0003e0u | addr << 16 | e->mod);     /* MOV mod, addr */
    op(e, 8, 0xf2e00000u | (unsigned)div << 5 | e->mod);
    op(e, 9, 0xd71f0800u | k << 5 | e->mod);         /* BRAA p, mod */
    put(e->code + e->target, 0xd65f0000u | ret << 5, 4);
}

static int begin(example *e) {
    return mp_ia_begin(&e->g, &e->c, &e->map);
}

static void advance(example *e, unsigned n) {
    CHECK(begin(e) && !mp_ia_after_protection(&e->g));
    for (unsigned i = 0; i < n; ++i) {
        mp_cpu_stop stop = mp_ia_step(&e->g);
        if (i == 5) {
            CHECK(stop == MP_CPU_SVC && e->writes == 1 && e->g.stores == 1);
            CHECK(mp_ia_step(&e->g) == MP_CPU_FAULT); /* cannot self-resume */
            e->closed = 1;
            CHECK(mp_ia_after_protection(&e->g) && !mp_ia_after_protection(&e->g));
        } else CHECK(stop == MP_CPU_LIMIT);
    }
}

static void reject(example *e, mp_cpu_stop why) {
    const unsigned writes = e->writes;
    uint8_t snapshot[sizeof e->data];
    memcpy(snapshot, e->data, sizeof snapshot);
    mp_cpu before;
    memcpy(&before, &e->c, sizeof before);
    CHECK(mp_ia_step(&e->g) == why && !e->g.branches && e->writes == writes);
    CHECK(!memcmp(&before, &e->c, sizeof before) && !memcmp(snapshot, e->data, sizeof snapshot));
    const unsigned fetches = e->fetches;
    CHECK(mp_ia_step(&e->g) == MP_CPU_FAULT && e->fetches == fetches);
}

static void layout_tests(void) {
    for (unsigned k = 0; k < 31; ++k) {
        example e;
        setup(&e, k);
        advance(&e, 10);
        CHECK(e.c.pc == e.map.raw.base + e.map.raw.text_offset + e.target);
        CHECK(e.c.nzcv == 0xa0000000u && e.g.signs == 1 && e.g.branches == 1);
        CHECK(e.reads == 2 && e.writes == 1 && read64(e.data + e.slot) == e.c.x[k]);
        CHECK(mp_ia_step(&e.g) == MP_CPU_EXIT && e.fetches == 11);
        CHECK(mp_ia_step(&e.g) == MP_CPU_FAULT && e.fetches == 11);
    }
}

static void flips(void) {
    example e;
    for (unsigned bit = 0; bit < 64; ++bit) {
        const uint64_t flip = UINT64_C(1) << bit;
        setup(&e, 2);
        e.encoded[e.slot + bit / 8] ^= (uint8_t)(1u << (bit % 8));
        memcpy(e.data, e.encoded, sizeof e.data);
        CHECK(!begin(&e) && !e.fetches);
        for (unsigned i = 0; i < 6; ++i) {
            setup(&e, 2);
            advance(&e, i < 2 ? 2 : i == 2 ? 4 : 9);
            switch (i) {
            case 0: case 3: e.c.x[e.p] ^= flip; break;
            case 1: case 4: e.c.x[e.mod] ^= flip; break;
            case 2: e.c.x[(e.p + 5) % 31] ^= flip; break;
            case 5: e.data[e.slot + bit / 8] ^= (uint8_t)(1u << (bit % 8)); break;
            }
            reject(&e, i == 2 ? MP_CPU_FAULT : MP_CPU_UNSUPPORTED);
        }
    }
}

static void controls(void) {
    example e;
    setup(&e, 0); e.map.live = e.encoded; CHECK(!begin(&e));
    setup(&e, 0); e.map.guest_key = (MPGuestAuth){0}; CHECK(!begin(&e));
    setup(&e, 0); e.manifest.records[0].target_offset += 4; CHECK(!begin(&e));
    setup(&e, 0); e.manifest.records[0].key = MP_R12_IB; CHECK(!begin(&e));
    setup(&e, 0); e.manifest.count = 0; CHECK(!begin(&e));
    setup(&e, 0); e.data[0] ^= 1; CHECK(!begin(&e));
    setup(&e, 0); e.c.pc += e.target; CHECK(!begin(&e));
    setup(&e, 0); advance(&e, 0); e.corrupt_fetch = 1; reject(&e, MP_CPU_FAULT);
    setup(&e, 0); advance(&e, 0); e.corrupt_read = 1; reject(&e, MP_CPU_FAULT);
    setup(&e, 0); advance(&e, 4); e.drop = 1; reject(&e, MP_CPU_FAULT);
    setup(&e, 0); advance(&e, 9); e.c.pc -= 4; reject(&e, MP_CPU_FAULT);
    /* A trap alone cannot publish missing or changed data. */
    setup(&e, 0); op(&e, 4, 0xd4001001u); advance(&e, 4);
    CHECK(mp_ia_step(&e.g) == MP_CPU_SVC && !mp_ia_after_protection(&e.g));
    CHECK(!e.writes && mp_ia_step(&e.g) == MP_CPU_FAULT);
    setup(&e, 0); advance(&e, 5); CHECK(mp_ia_step(&e.g) == MP_CPU_SVC);
    e.data[e.slot] ^= 1;
    CHECK(!mp_ia_after_protection(&e.g));
    e.data[e.slot] ^= 1;
    CHECK(!mp_ia_after_protection(&e.g) && mp_ia_step(&e.g) == MP_CPU_FAULT);
    setup(&e, 0); op(&e, 6, 0xf9000465u); advance(&e, 6);
    e.closed = 0; /* even if the outer memory callback would accept it */
    reject(&e, MP_CPU_FAULT);
    setup(&e, 0); advance(&e, 9); e.g.map.guest_key.key_hi ^= 1;
    reject(&e, MP_CPU_UNSUPPORTED);
    /* Numerical equality without the corresponding retired dataflow. */
    setup(&e, 0); e.c.x[e.r] = read64(e.encoded + e.slot);
    op(&e, 0, 0xaa0403e4u); advance(&e, 2); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); e.c.x[e.p] = e.c.pc + e.target;
    op(&e, 1, 0xaa0003e0u); advance(&e, 2); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 3, 0xaa0503e5u); advance(&e, 4);
    e.c.x[5] = e.c.x[0]; reject(&e, MP_CPU_FAULT);
    setup(&e, 0); op(&e, 6, 0xaa0003e0u); advance(&e, 9); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 7, 0xaa0003e0u); advance(&e, 9); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 9, 0xaa0103e1u); op(&e, 10, 0xd71f0801u);
    advance(&e, 10); reject(&e, MP_CPU_UNSUPPORTED);
    /* Width, alternate keys, SP modifiers, link forms and ordinary jumps. */
    setup(&e, 0); op(&e, 0, 0xb9400864u); advance(&e, 0); reject(&e, MP_CPU_FAULT);
    setup(&e, 0); op(&e, 4, 0xb9000865u); advance(&e, 4); reject(&e, MP_CPU_FAULT);
    setup(&e, 0); op(&e, 2, 0xdac10420u); advance(&e, 2); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 2, 0xdac103e0u); advance(&e, 2); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 9, 0xd73f0801u); advance(&e, 9); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 9, 0xd71f0c01u); advance(&e, 9); reject(&e, MP_CPU_UNSUPPORTED);
    setup(&e, 0); op(&e, 9, 0x14000003u); advance(&e, 10);
    CHECK(e.c.pc == e.map.raw.base + e.map.raw.text_offset + e.target);
    reject(&e, MP_CPU_FAULT);
    CHECK(e.fetches == 10);
}

int main(void) {
    layout_tests();
    flips();
    controls();
    puts("guestia: 31 register/layout cases, 448 one-bit rejections, lineage and scope controls");
    return 0;
}
