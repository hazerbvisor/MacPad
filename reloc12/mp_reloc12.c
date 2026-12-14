#include "mp_reloc12.h"

#include <string.h>

enum { PAGE = 16384, EMPTY = 0xffff };

static int overlaps(const void *a, size_t na, const void *b, size_t nb) {
    const uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? y - x < na : x - y < nb;
}

static int layout(const mp_reloc12_input *in) {
    const uint64_t limit = UINT64_C(1) << 48;
    /* Require ordered, disjoint spans and validate sums before adding. */
    return in && in->encoded && in->pointer_format == 12 && !in->imports &&
           in->page_size == PAGE && in->page_count && in->page_count <= MP_R12_PAGES &&
           in->data_size > (size_t)(in->page_count - 1) * PAGE &&
           in->data_size <= (size_t)in->page_count * PAGE && !(in->data_size & 7) &&
           in->page_start[in->page_count - 1] != EMPTY &&
           in->base && in->base < limit && !(in->base % PAGE) &&
           in->data_offset < limit - in->base && !(in->data_offset % PAGE) &&
           in->data_size <= limit - in->base - in->data_offset &&
           in->text_offset && !(in->text_offset & 3) && in->text_offset < in->data_offset &&
           in->text_size && !(in->text_size & 3) &&
           in->text_size <= in->data_offset - in->text_offset;
}

static int decode(const mp_reloc12_input *in, uint64_t word, mp_reloc12_record *r) {
    /* mach-o/fixup-chains.h: rebase target:43 + high8:8 or auth target:32
     * + diversity:16 + addrDiv:1 + key:2. Both use next:11 bind:1 auth:1.
     * ARM64E_USERLAND24 uses VM offsets; no absolute rebases or imports. */
    if (word & (UINT64_C(1) << 62)) return 0;
    r->authenticated = (uint8_t)(word >> 63);
    if (r->authenticated) {
        r->target_offset = (uint32_t)word;
        r->diversity = (uint16_t)(word >> 32);
        r->addr_div = (uint8_t)((word >> 48) & 1);
        r->key = (mp_reloc12_key)((word >> 49) & 3);
    } else {
        if ((word >> 43) & 255) return 0; /* TBI off: reject, never mask tags. */
        r->target_offset = word & ((UINT64_C(1) << 43) - 1);
    }
    /* This fixture contains function references only. Even an in-section
     * target must later match its exact, independently expected offset. */
    return !(r->target_offset & 3) && r->target_offset >= in->text_offset &&
           r->target_offset - in->text_offset <= in->text_size - 4;
}

int mp_reloc12_read(const mp_reloc12_input *in, mp_reloc12_plan *out) {
    if (!out || (in && (overlaps(in, sizeof *in, out, sizeof *out) ||
        (in->encoded && overlaps(in->encoded, in->data_size, out, sizeof *out))))) return 0;
    *out = (mp_reloc12_plan){0};
    if (!layout(in)) return 0;

    mp_reloc12_plan plan = {0};
    for (size_t i = 0; i < in->page_count; ++i) {
        size_t at = in->page_start[i];
        if (at == EMPTY) continue;
        for (;;) {
            const size_t slot = i * PAGE + at;
            if (at > PAGE - 8 || (at & 7) || slot > in->data_size - 8 ||
                plan.count == MP_R12_SLOTS) return 0;
            uint64_t word = 0;
            for (unsigned j = 0; j < 8; ++j)
                word |= (uint64_t)in->encoded[slot + j] << (8 * j);
            mp_reloc12_record *r = &plan.records[plan.count++];
            r->slot_offset = in->data_offset + slot;
            if (!decode(in, word, r)) return 0;
            size_t next = (size_t)((word >> 51) & 0x7ffu);
            if (!next) break;
            at += next * 8; /* Strictly forward; recheck this page before access. */
        }
    }
    *out = plan;
    return 1;
}

static int matches(const mp_reloc12_record *a, const mp_reloc12_record *b) {
    return a->slot_offset == b->slot_offset && a->target_offset == b->target_offset &&
           a->authenticated == b->authenticated && a->key == b->key &&
           a->diversity == b->diversity && a->addr_div == b->addr_div;
}

int mp_reloc12_apply(const mp_reloc12_input *in, const mp_reloc12_plan *expected,
                     const MPGuestAuth *auth, uint8_t *data, size_t size) {
    mp_reloc12_plan plan;
    uint64_t value[MP_R12_SLOTS];
    if (!expected || !data || !mp_reloc12_read(in, &plan) || size != in->data_size ||
        expected->count != plan.count || overlaps(data, size, in, sizeof *in) ||
        overlaps(data, size, expected, sizeof *expected) ||
        (auth && overlaps(data, size, auth, sizeof *auth)) ||
        overlaps(data, size, in->encoded, size) || memcmp(data, in->encoded, size)) return 0;

    /* Never trust offsets from the caller's manifest for addressing. Reject
     * auth-to-plain changes, missing tails and all other metadata drift. */
    for (size_t i = 0; i < plan.count; ++i) {
        const mp_reloc12_record *r = &plan.records[i];
        if (!matches(r, &expected->records[i])) return 0;
        uint64_t target = in->base + r->target_offset;
        if (!r->authenticated) {
            value[i] = target;
        } else if (r->key != MP_R12_IA || !r->addr_div ||
                   !mp_guest_auth_sign(auth, target, in->base + r->slot_offset,
                                       r->diversity, (uint8_t)r->key, r->addr_div, &value[i])) {
            return 0;
        }
    }
    /* All fallible checks are complete, and every destination is disjoint. */
    for (size_t i = 0; i < plan.count; ++i) {
        size_t at = (size_t)(plan.records[i].slot_offset - in->data_offset);
        for (unsigned j = 0; j < 8; ++j) data[at + j] = (uint8_t)(value[i] >> (8 * j));
    }
    return 1;
}
