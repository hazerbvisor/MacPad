#include "mp_reloc12.h"
#include "../cpu/mp_cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "reloc12:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)

enum { PAGE = 16384, TEXT = 4096, DATA = PAGE };
static const uint64_t first = UINT64_C(0x8009123400001000);
static const MPGuestAuth guest = {
    UINT64_C(0x0123456789abcdef), UINT64_C(0x0fedcba987654321)
};
static const mp_reloc12_plan expected = {
    .count = 2, .records = {
        {DATA, TEXT, 0x1234, 1, 1, MP_R12_IA},
        {DATA + 8, TEXT, 0, 0, 0, MP_R12_IA}
    }
};

static mp_reloc12_input fixture(const uint8_t *slots) {
    return (mp_reloc12_input){
        .base = UINT64_C(0x100000000), .text_offset = TEXT, .text_size = 8,
        .data_offset = DATA, .encoded = slots, .data_size = 16,
        .pointer_format = 12, .page_size = PAGE, .page_count = 1
    };
}

static uint64_t le64(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; ++i) v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static void put(uint8_t *p, uint64_t v) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

static void reject(const mp_reloc12_input *in, const mp_reloc12_plan *manifest,
                   const MPGuestAuth *key, uint8_t *data, size_t size) {
    uint8_t saved[16];
    memcpy(saved, data, sizeof saved);
    CHECK(!mp_reloc12_apply(in, manifest, key, data, size));
    CHECK(!memcmp(data, saved, sizeof saved));
}

static void invalid(mp_reloc12_input in) {
    mp_reloc12_plan out = expected;
    CHECK(!mp_reloc12_read(&in, &out));
    CHECK(!out.count && !out.records[0].target_offset && !out.records[1].slot_offset);
}

static void malformed(void) {
    uint8_t bytes[PAGE + 8] = {0}, copy[16];
    put(bytes, first);
    put(bytes + 8, TEXT);
    memcpy(copy, bytes, sizeof copy);
    mp_reloc12_input in = fixture(bytes);
    mp_reloc12_plan out;
    CHECK(!mp_reloc12_read(NULL, &out) && !out.count);
    CHECK(!mp_reloc12_read(&in, NULL));
    CHECK(!mp_reloc12_apply(&in, &expected, &guest, NULL, 16));
    reject(NULL, &expected, &guest, copy, 16);
    reject(&in, NULL, &guest, copy, 16);
    reject(&in, &expected, NULL, copy, 16);
    reject(&in, &expected, &(MPGuestAuth){0}, copy, 16);
    reject(&in, &expected, &guest, bytes, 16); /* alias */
    reject(&in, &expected, &guest, copy, 15);

    /* Vary both raw records, including every metadata bit, all bind/next
     * bits, valid but different targets and an omitted second slot. */
    for (unsigned b = 0; b < 128; ++b) {
        bytes[b / 8] ^= (uint8_t)(1u << (b % 8));
        memcpy(copy, bytes, 16);
        reject(&in, &expected, &guest, copy, 16);
        bytes[b / 8] ^= (uint8_t)(1u << (b % 8));
    }
    for (size_t n = 0; n < 16; ++n) {
        in.data_size = n;
        invalid(in);
    }
    in = fixture(bytes);
#define BAD(field, value) do { mp_reloc12_input m = in; m.field = (value); invalid(m); } while (0)
    BAD(base, 0); BAD(base, 1); BAD(base, (UINT64_C(1) << 48) - PAGE);
    BAD(text_offset, 0); BAD(text_size, UINT64_MAX); BAD(text_size, 3);
    BAD(text_offset, DATA - 4); BAD(data_offset, UINT64_MAX);
    BAD(data_offset, 0); BAD(data_size, PAGE + 8);
    BAD(encoded, NULL); BAD(pointer_format, 6); BAD(imports, 1);
    BAD(page_size, 4096); BAD(page_count, 0); BAD(page_count, MP_R12_PAGES + 1);
    BAD(page_start[0], 4); BAD(page_start[0], 16);
    BAD(page_start[0], 0x8000); BAD(page_start[0], 0xffff);
#undef BAD
    /* Inspect all key classes and address diversity states. Even a matching
     * manifest cannot make the signer accept an unsupported variant. */
    for (unsigned k = 0; k < 4; ++k) {
        for (unsigned d = 0; d < 2; ++d) {
            put(bytes, (first & ~(UINT64_C(7) << 48)) | ((uint64_t)(2 * k + d) << 48));
            CHECK(mp_reloc12_read(&in, &out) && out.count == 2);
            const mp_reloc12_record *r = &out.records[0];
            CHECK(r->authenticated && r->key == (mp_reloc12_key)k &&
                  r->addr_div == d && r->diversity == 0x1234);
            memcpy(copy, bytes, 16);
            if (k || !d) reject(&in, &out, &guest, copy, 16);
        }
    }
    /* Replacing the authenticated slot with a plausible plain pointer
     * must fail even though both targets match. */
    put(bytes, (UINT64_C(1) << 51) | TEXT);
    memcpy(copy, bytes, 16);
    reject(&in, &expected, &guest, copy, 16);
    put(bytes, first);
    memcpy(copy, bytes, 16);
    mp_reloc12_plan changed = expected;
    changed.records[1].slot_offset = DATA;
    reject(&in, &changed, &guest, copy, 16);
    changed.records[1].slot_offset = UINT64_MAX;
    reject(&in, &changed, &guest, copy, 16);
    put(copy + 8, in.base + TEXT); /* mutable slot already rebased */
    reject(&in, &expected, &guest, copy, 16);
    put(bytes + 8, (UINT64_C(1) << 43) | TEXT); /* high8 */
    invalid(in);
    put(bytes + 8, (UINT64_C(1) << 42) | TEXT); /* target bit 42 */
    invalid(in);
    put(bytes + 8, TEXT + 8); /* just outside text */
    invalid(in);
    put(bytes + 8, (UINT64_C(1) << 62) | TEXT);
    invalid(in);
    put(bytes, first | (UINT64_C(1) << 62));
    put(bytes + 8, TEXT);
    invalid(in);
}

static void boundaries(void) {
    uint8_t bytes[2 * PAGE + 8] = {0}, data[sizeof bytes];
    mp_reloc12_input in = fixture(bytes);
    in.data_size = sizeof bytes;
    in.page_count = 3;
    in.page_start[0] = PAGE - 8;
    in.page_start[1] = 0xffff;
    put(bytes + PAGE - 8, TEXT);
    put(bytes + 2 * PAGE, TEXT + 4);
    mp_reloc12_plan plain = {
        .count = 2, .records = {
            {DATA + PAGE - 8, TEXT, 0, 0, 0, MP_R12_IA},
            {DATA + 2 * PAGE, TEXT + 4, 0, 0, 0, MP_R12_IA}
        }
    };
    memcpy(data, bytes, sizeof data);
    CHECK(mp_reloc12_apply(&in, &plain, NULL, data, sizeof data));
    CHECK(le64(data + PAGE - 8) == in.base + TEXT);
    CHECK(le64(data + 2 * PAGE) == in.base + TEXT + 4);
    CHECK(!memcmp(data + PAGE, bytes + PAGE, PAGE));
    put(bytes + PAGE - 8, (UINT64_C(1) << 51) | TEXT);
    invalid(in); /* crosses the page, even if the following byte exists */
    /* A plain target may use its top (43rd) offset bit. */
    in = fixture(bytes);
    in.text_offset += UINT64_C(1) << 42;
    in.data_offset += UINT64_C(1) << 42;
    in.data_size = 8;
    plain.count = 1;
    plain.records[0].slot_offset = in.data_offset;
    plain.records[0].target_offset = in.text_offset;
    put(bytes, in.text_offset);
    memcpy(data, bytes, 8);
    CHECK(mp_reloc12_apply(&in, &plain, NULL, data, 8));
    CHECK(le64(data) == in.base + in.text_offset);

    in = fixture(bytes);
    in.data_size = (MP_R12_SLOTS + 1) * 8;
    for (size_t i = 0; i < MP_R12_SLOTS; ++i) put(bytes + 8 * i, first);
    put(bytes + MP_R12_SLOTS * 8, TEXT);
    invalid(in);
    put(bytes + (MP_R12_SLOTS - 1) * 8, TEXT);
    mp_reloc12_plan out;
    CHECK(mp_reloc12_read(&in, &out) && out.count == MP_R12_SLOTS);
}

/* Separate guest stub immediately before the image, not within its text.
 * Only this test emulates a single exact BRAA after the stock interpreter
 * rejects it. Never ask the production mapper to admit arm64e. */
typedef struct {
    uint64_t base;
    const uint8_t *text, *data;
    uint8_t stub[16];
    unsigned reads, target_fetches;
} probe;

static int fetch(void *context, uint64_t pc, uint8_t *out, size_t n) {
    probe *p = context;
    if (n != 4 || pc % 4) return 0;
    uint64_t at = pc - (p->base - PAGE);
    if (at <= sizeof p->stub - 4) {
        memcpy(out, p->stub + at, n);
        return 1;
    }
    at = pc - (p->base + TEXT);
    if (at > 4) return 0;
    memcpy(out, p->text + at, n);
    ++p->target_fetches;
    return 1;
}

static int read_slot(void *context, uint64_t addr, uint8_t *out, size_t n) {
    probe *p = context;
    if (n != 8 || addr != p->base + DATA || p->reads) return 0;
    memcpy(out, p->data, n);
    ++p->reads;
    return 1;
}

static int branch(probe *p, mp_cpu *c) {
    const uint64_t slot = p->base + DATA, target = p->base + TEXT;
    if (c->pc != p->base - PAGE + 12 || (le64(p->stub + 8) >> 32) != 0xd71f0a11 ||
        p->reads != 1 || p->target_fetches ||
        c->x[17] != ((UINT64_C(0x1234) << 48) | slot) ||
        !mp_guest_auth_verify(&guest, c->x[16], target, slot, 0x1234, 0, 1)) return 0;
    c->pc = target; /* Independently pinned target, never a masked register. */
    return 1;
}

static void through_slot(uint64_t base, const uint8_t *code, const uint8_t *data,
                         int wrong_modifier, int allow) {
    probe p = {.base = base, .text = code, .data = data};
    mp_cpu c = {.pc = base - PAGE};
    /* ADR X17,+0x8000; LDR X16,[X17]; MOVK X17,#0x1234,LSL#48; BRAA X16,X17. */
    put(p.stub, UINT64_C(0xf940023010040011));
    put(p.stub + 8, UINT64_C(0xd71f0a11f2e24691));
    if (wrong_modifier) p.stub[8] ^= 0x20; /* #0x1235 */
    CHECK(mp_cpu_run_mapped(&c, 4, fetch, read_slot, NULL, &p) == MP_CPU_UNSUPPORTED);
    CHECK(c.pc == base - PAGE + 12 && c.x[16] == le64(data) && p.reads == 1);
    CHECK(c.x[17] == (((uint64_t)(0x1234 + wrong_modifier) << 48) | (base + DATA)));
    CHECK(!p.target_fetches && branch(&p, &c) == allow);
    if (allow) {
        CHECK(c.pc == base + TEXT);
        CHECK(mp_cpu_run_mapped(&c, 2, fetch, read_slot, NULL, &p) == MP_CPU_EXIT);
        CHECK(c.x[0] == 42 && p.target_fetches == 2);
    } else {
        CHECK(c.pc == base - PAGE + 12 && !p.target_fetches);
    }
}

static void slide(const uint8_t code[8], const uint8_t slots[16],
                  uint64_t shift, uint64_t signed_word) {
    uint8_t data[16];
    mp_reloc12_input in = fixture(slots);
    in.base += shift;
    memcpy(data, slots, sizeof data);
    CHECK(mp_reloc12_apply(&in, &expected, &guest, data, sizeof data));
    CHECK(le64(slots) == first && le64(slots + 8) == TEXT);
    CHECK(le64(data) == signed_word && le64(data + 8) == in.base + TEXT);
    CHECK(mp_guest_auth_verify(&guest, le64(data), in.base + TEXT, in.base + DATA, 0x1234, 0, 1));
    reject(&in, &expected, &guest, data, 16); /* no second application */

    /* Direct ordinary entry, independently from the dedicated stub. */
    mp_cpu c = {.pc = le64(data + 8)};
    CHECK(mp_cpu_run(&c, code, 8, in.base + TEXT, 2) == MP_CPU_EXIT && c.x[0] == 42);
    through_slot(in.base, code, data, 0, 1);
    through_slot(in.base, code, data, 1, 0);
    through_slot(in.base, code, data + 8, 0, 0); /* unsigned target */
    for (unsigned i = 0; i < 64; ++i) {
        put(data, signed_word ^ (UINT64_C(1) << i));
        through_slot(in.base, code, data, 0, 0);
    }
    put(data, signed_word);
    through_slot(in.base ^ UINT64_C(0x200000), code, data, 0, 0); /* stale slide */
}

int main(int argc, char **argv) {
    uint8_t slots[16], code[8];
    CHECK(argc == 1 || argc == 2);
    put(slots, first);
    put(slots + 8, TEXT);
    put(code, UINT64_C(0xd65f03c052800540));
    if (argc == 2) {
        /* Only after fixtures/arm64e/check.py. Pin the two exact spans
         * independently in this process before interpreting anything. */
        FILE *f = fopen(argv[1], "rb");
        CHECK(f && !fseek(f, TEXT, SEEK_SET) && fread(code, 1, 8, f) == 8);
        CHECK(!fseek(f, DATA, SEEK_SET) && fread(slots, 1, 16, f) == 16);
        CHECK(!fclose(f) && le64(code) == UINT64_C(0xd65f03c052800540));
        CHECK(le64(slots) == first && le64(slots + 8) == TEXT);
    }
    malformed();
    boundaries();
    slide(code, slots, 0, UINT64_C(0x5b38000100001000));
    slide(code, slots, 0x200000, UINT64_C(0x4a3c000100201000));
    printf("PASS: %s USERLAND24, two slides, guest IA + plain, no partial writes; plain entry and test-only BRAA stub returned 42\n",
           argc == 2 ? "linked" : "synthetic");
    return 0;
}
