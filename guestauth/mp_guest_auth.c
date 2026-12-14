#include "mp_guest_auth.h"

/* Reference implementation, using Arm's ComputePAC cell numbering (low
 * nibble first). Explicit synthetic guest keys only. This is not a
 * constant-time implementation for use with secrets. See README.md. */

static const uint8_t cells[16] = {
    13, 6, 11, 0, 7, 12, 1, 10, 8, 3, 14, 5, 2, 9, 4, 15
};
static const uint8_t sbox[16] = {
    11, 6, 8, 15, 12, 0, 9, 14, 3, 7, 4, 5, 13, 2, 1, 10
};
static const uint8_t inverse[16] = {
    5, 14, 13, 8, 10, 11, 1, 9, 2, 6, 15, 0, 4, 12, 7, 3
};

static unsigned cell(uint64_t x, unsigned n) {
    return (unsigned)((x >> (n * 4)) & 15);
}

static uint64_t substitute(uint64_t x, const uint8_t table[16]) {
    uint64_t result = 0;
    for (unsigned i = 0; i < 16; ++i)
        result |= (uint64_t)table[cell(x, i)] << (4 * i);
    return result;
}

static uint64_t permute(uint64_t x, int backwards) {
    uint64_t result = 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned from = backwards ? i : cells[i];
        unsigned to = backwards ? cells[i] : i;
        result |= (uint64_t)cell(x, from) << (4 * to);
    }
    return result;
}

/* The circulant matrix mixes a row's two neighbors rotated one bit left
 * per cell, and the opposite row rotated two. Operate on all rows at once. */
static uint64_t mix(uint64_t x) {
    uint64_t lo = UINT64_C(0x1111111111111111);
    uint64_t one = ((x << 1) & ~lo) | ((x >> 3) & lo);
    uint64_t two = ((one << 1) & ~lo) | ((one >> 3) & lo);
    return ((one >> 16) | (one << 48)) ^ ((one >> 48) | (one << 16))
         ^ ((two >> 32) | (two << 32));
}

static uint64_t next_tweak(uint64_t x) {
    static const uint8_t order[16] = {
        4, 5, 6, 7, 11, 2, 3, 8, 12, 13, 14, 15, 0, 1, 10, 9
    };
    uint64_t result = 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned c = cell(x, order[i]);
        /* One LFSR step for cells 2,4,7,11,12,14,15. */
        if ((0xd894u >> i) & 1u)
            c = (c >> 1) | (((c ^ (c >> 1)) & 1u) << 3);
        result |= (uint64_t)c << (4 * i);
    }
    return result;
}

/* QARMA-64, five rounds, sigma-2. Store all tweak values so the inverse
 * half reuses the very same schedule. */
static uint64_t compute_pac(const MPGuestAuth *ctx, uint64_t data, uint64_t mod) {
    static const uint64_t rc[5] = {
        0, UINT64_C(0x13198a2e03707344), UINT64_C(0xa4093822299f31d0),
        UINT64_C(0x082efa98ec4e6c89), UINT64_C(0x452821e638d01377)
    };
    const uint64_t alpha = UINT64_C(0xc0ac29b7c97c50dd);
    const uint64_t w = ctx->key_hi, k = ctx->key_lo;
    const uint64_t reflected = ((w >> 1) | (w << 63)) ^ (w >> 63);
    uint64_t tweaks[6] = { mod };
    uint64_t x = data ^ w;
    for (unsigned i = 0; i < 5; ++i) {
        x ^= k ^ tweaks[i] ^ rc[i];
        if (i != 0) x = mix(permute(x, 0));
        x = substitute(x, sbox);
        tweaks[i + 1] = next_tweak(tweaks[i]);
    }

    x = substitute(mix(permute(x ^ reflected ^ tweaks[5], 0)), sbox);
    x = permute(mix(permute(x, 0)) ^ k, 1);
    x = permute(mix(substitute(x, inverse)), 1) ^ w ^ tweaks[5];

    for (unsigned n = 5; n != 0; --n) {
        x = substitute(x, inverse);
        if (n != 1) x = permute(mix(x), 1);
        x ^= k ^ tweaks[n - 1] ^ rc[n - 1] ^ alpha;
    }
    return x ^ reflected;
}

int mp_guest_auth_sign(const MPGuestAuth *ctx, uint64_t target, uint64_t slot,
                       uint16_t diversity, uint8_t key, uint8_t addr_div,
                       uint64_t *result) {
    if (!ctx || !result || (ctx->key_hi | ctx->key_lo) == 0 ||
        key != 0 || addr_div != 1 || target == 0 || slot == 0 ||
        (target & 3) || (slot & 7) || ((target | slot) >> 48))
        return 0;
    uint64_t modifier = ((uint64_t)diversity << 48) | slot;
    uint64_t code = compute_pac(ctx, target, modifier);
    /* VA bits 0..47; bit 55 selects the lower VA range and stays zero. */
    *result = target | (code & UINT64_C(0xff7f000000000000));
    return 1;
}

int mp_guest_auth_verify(const MPGuestAuth *ctx, uint64_t signed_value,
                         uint64_t target, uint64_t slot, uint16_t diversity,
                         uint8_t key, uint8_t addr_div) {
    uint64_t expected;
    return mp_guest_auth_sign(ctx, target, slot, diversity, key, addr_div, &expected)
        && signed_value == expected;
}

#ifdef MP_GUEST_AUTH_TEST
/* Keep the raw primitive private; use the published full-width vector to
 * check the bits that pointer authentication deliberately does not store. */
int mp_guest_auth_known_answer(void) {
    const MPGuestAuth kat = {
        UINT64_C(0x84be85ce9804e94b), UINT64_C(0xec2802d4e0a488e9)
    };
    return compute_pac(&kat, UINT64_C(0xfb623599da6e8127),
                       UINT64_C(0x477d469dec0b8762)) == UINT64_C(0xc003b93999b33765);
}
#endif
