#include "mp_guest_auth.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "guestauth:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)

int mp_guest_auth_known_answer(void);

static const MPGuestAuth guest = {
    UINT64_C(0x0123456789abcdef), UINT64_C(0x0fedcba987654321)
};
static const uint64_t entry = UINT64_C(0x100001000);
static const uint64_t address = UINT64_C(0x100004000);
static const uint64_t shift = UINT64_C(0x200000);

static void check_fixture(uint64_t slide, uint64_t expected) {
    const uint64_t target = entry + slide;
    const uint64_t slot = address + slide;
    const uint64_t other_slot = address + (shift - slide);
    MPGuestAuth other = guest;
    uint64_t signed_word = 0;
    CHECK(mp_guest_auth_sign(&guest, target, slot, 0x1234, 0, 1, &signed_word));
    CHECK(signed_word == expected);
    CHECK(mp_guest_auth_verify(&guest, signed_word, target, slot, 0x1234, 0, 1));

    /* Every one-bit modification must fail for a fixed trusted target.
     * Include bit 55 (VA range selector) and changes in the address itself. */
    for (unsigned bit = 0; bit < 64; ++bit) {
        uint64_t damaged = signed_word ^ (UINT64_C(1) << bit);
        CHECK(!mp_guest_auth_verify(&guest, damaged, target, slot, 0x1234, 0, 1));
    }
    CHECK(!mp_guest_auth_verify(&guest, target, target, slot, 0x1234, 0, 1));
    CHECK(!mp_guest_auth_verify(&guest, signed_word, target + 4, slot, 0x1234, 0, 1));
    CHECK(!mp_guest_auth_verify(&guest, signed_word, target, other_slot, 0x1234, 0, 1));
    CHECK(!mp_guest_auth_verify(&guest, signed_word, target, slot, 0x1235, 0, 1));
    other.key_hi ^= 1;
    CHECK(!mp_guest_auth_verify(&other, signed_word, target, slot, 0x1234, 0, 1));
    other = guest;
    other.key_lo ^= 1;
    CHECK(!mp_guest_auth_verify(&other, signed_word, target, slot, 0x1234, 0, 1));
    CHECK(mp_guest_auth_verify(&guest, signed_word, target, slot, 0x1234, 0, 1));
}

static void invalid(const MPGuestAuth *ctx, uint64_t target, uint64_t slot,
                    uint8_t key, uint8_t addr_div) {
    uint64_t output = UINT64_MAX;
    CHECK(!mp_guest_auth_sign(ctx, target, slot, 0x1234, key, addr_div, &output));
    CHECK(output == UINT64_MAX);
    CHECK(!mp_guest_auth_verify(ctx, UINT64_C(0x5b38000100001000), target, slot,
                                0x1234, key, addr_div));
}

int main(void) {
    const MPGuestAuth unset = { 0, 0 };
    uint64_t word;
    CHECK(mp_guest_auth_known_answer());
    check_fixture(0, UINT64_C(0x5b38000100001000));
    check_fixture(shift, UINT64_C(0x4a3c000100201000));

    CHECK(mp_guest_auth_sign(&guest, entry, address, 0, 0, 1, &word));
    CHECK(word == UINT64_C(0x7b68000100001000));
    CHECK(mp_guest_auth_sign(&guest, entry, address, UINT16_MAX, 0, 1, &word));
    CHECK(word == UINT64_C(0x9c13000100001000));
    CHECK(!mp_guest_auth_sign(&guest, entry, address, 0x1234, 0, 1, NULL));
    invalid(NULL, entry, address, 0, 1);
    invalid(&unset, entry, address, 0, 1);
    invalid(&guest, 0, address, 0, 1);
    invalid(&guest, entry, 0, 0, 1);
    invalid(&guest, entry + 2, address, 0, 1);
    invalid(&guest, entry, address + 4, 0, 1);
    invalid(&guest, entry | (UINT64_C(1) << 48), address, 0, 1);
    invalid(&guest, entry, address | (UINT64_C(1) << 48), 0, 1);
    invalid(&guest, UINT64_C(0x5b38000100001000), address, 0, 1);
    for (unsigned i = 0; i <= UINT8_MAX; ++i) {
        if (i != 0) invalid(&guest, entry, address, (uint8_t)i, 1);
        if (i != 1) invalid(&guest, entry, address, 0, (uint8_t)i);
    }
    puts("guestauth: QARMA5 KAT, two synthetic slides, 128 bit flips and context checks passed");
    return 0;
}
