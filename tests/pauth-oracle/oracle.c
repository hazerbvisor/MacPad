/* Differential test only: integer fixture addresses, never dereferenced.
 * This program runs as a freestanding guest in QEMU virt, not on the host. */
#include "mp_guest_auth.h"
#include "../selfrebase7/vectors.h"

static void install_fixture_key(MPGuestAuth key) {
    __asm__ volatile("msr apiakeyhi_el1, %0\n"
                     "msr apiakeylo_el1, %1\n"
                     "isb" : : "r"(key.key_hi), "r"(key.key_lo) : "memory");
}

static uint64_t sign_oracle(uint64_t address, uint64_t modifier) {
    __asm__ volatile("pacia %0, %1" : "+r"(address) : "r"(modifier));
    return address;
}

static uint64_t auth_oracle(uint64_t word, uint64_t modifier) {
    __asm__ volatile("autia %0, %1" : "+r"(word) : "r"(modifier));
    return word;
}

static uint64_t next(uint64_t *state) {
    *state = *state * UINT64_C(6364136223846793005) + 1;
    return *state;
}

const char *test_vectors(void) {
    MPGuestAuth key = { UINT64_C(0x0123456789abcdef), UINT64_C(0x0fedcba987654321) };
    uint64_t target = UINT64_C(0x100001000), slot = UINT64_C(0x100004000);
    uint16_t diversity = 0x1234;
    uint64_t seed = UINT64_C(0x0d64e0005);
    for (unsigned i = 0; i < 516; ++i) {
        if (i == 1) {
            target += 0x200000;
            slot += 0x200000;
        } else if (i >= 2 && i < 6) {
            const uint64_t base = vectors[(i - 2) / 2].base;
            target = base + 0x1000;
            slot = base + ((i & 1) ? 0xc000 : 0x8000);
        } else if (i == 6) {
            target = 4;
            slot = 8;
            diversity = 0;
        } else if (i == 7) {
            target = UINT64_C(0xfffffffffffc);
            slot = UINT64_C(0xfffffffffff8);
            diversity = UINT16_MAX;
        } else if (i > 7) {
            key.key_hi = next(&seed);
            key.key_lo = next(&seed);
            target = (next(&seed) >> 16) & ~UINT64_C(3);
            slot = (next(&seed) >> 16) & ~UINT64_C(7);
            diversity = (uint16_t)(next(&seed) >> 48);
        }
        install_fixture_key(key);
        const uint64_t modifier = slot | ((uint64_t)diversity << 48);
        const uint64_t oracle = sign_oracle(target, modifier);
        if ((i == 0 && oracle != UINT64_C(0x5b38000100001000)) ||
            (i == 1 && oracle != UINT64_C(0x4a3c000100201000)) ||
            (i >= 2 && i < 6 && oracle != vectors[(i - 2) / 2].ia[i & 1]))
            return "incorrect QEMU profile";
        uint64_t actual;
        if (!mp_guest_auth_sign(&key, target, slot, diversity, 0, 1, &actual) ||
            actual != oracle || auth_oracle(actual, modifier) != target ||
            !mp_guest_auth_verify(&key, oracle, target, slot, diversity, 0, 1))
            return "positive differential failed";
        /* Never AUTIA deliberately invalid input: failure can trap on some cores.
         * Require exact rejection by the guest software verifier instead. */
        if (mp_guest_auth_verify(&key, oracle ^ (UINT64_C(1) << (i % 64)),
                                 target, slot, diversity, 0, 1))
            return "modified signature or address accepted";
        if (i == 0) {
            MPGuestAuth other = { key.key_lo, key.key_hi };
            if (mp_guest_auth_verify(&other, oracle, target, slot, diversity, 0, 1) ||
                mp_guest_auth_verify(&key, oracle, target, slot + 8, diversity, 0, 1) ||
                mp_guest_auth_verify(&key, oracle, target, slot, diversity ^ 1, 0, 1))
                return "cross-context signature accepted";
        }
    }
    return "PASS: 516 PACIA/AUTIA comparisons and 519 software rejections";
}
