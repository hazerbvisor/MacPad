#ifndef MACPAD_MP_RELOC12_H
#define MACPAD_MP_RELOC12_H

#include "../guestauth/mp_guest_auth.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_R12_PAGES = 16, MP_R12_SLOTS = 128 };
typedef enum { MP_R12_IA, MP_R12_IB, MP_R12_DA, MP_R12_DB } mp_reloc12_key;

typedef struct {
    /* Offsets from the guest image base. The base already includes slide. */
    uint64_t base, text_offset, text_size, data_offset;
    const uint8_t *encoded; /* Immutable, file-backed data section only. */
    size_t data_size;
    uint32_t imports;
    uint16_t pointer_format, page_size, page_count;
    /* One start per data page, relative to that page, or 0xffff for none.
     * The section begins at a page boundary. No multi-start lists. */
    uint16_t page_start[MP_R12_PAGES];
} mp_reloc12_input;

typedef struct {
    uint64_t slot_offset, target_offset; /* Image-relative, not file offsets. */
    uint16_t diversity;
    uint8_t authenticated, addr_div;
    mp_reloc12_key key; /* Zero for plain records; consult authenticated first. */
} mp_reloc12_record;

typedef struct {
    size_t count;
    mp_reloc12_record records[MP_R12_SLOTS];
} mp_reloc12_plan;

/* Original inert fixtures only. Not a Mach-O parser or execution gate.
 * All host objects must be stable and disjoint. One serialized owner.
 * 1 = full inventory, 0 = rejected with cleared output. An invalid
 * overlapping output is refused without clearing it. Never signs. */
int mp_reloc12_read(const mp_reloc12_input *in, mp_reloc12_plan *out);

/* Reparse and match an independently authored record manifest. Destination
 * must be a fresh, exact copy of encoded. Validate and prepare every slot
 * before changing any bytes. 1 = success, 0 = rejected with no writes.
 * Only plain and guest IA + address diversity are currently applicable. */
int mp_reloc12_apply(const mp_reloc12_input *in, const mp_reloc12_plan *expected,
                     const MPGuestAuth *auth, uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif
#endif
