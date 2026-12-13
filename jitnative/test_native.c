#include "mp_native.h"

#include <stdio.h>
#include <string.h>

static void word(uint8_t *out, uint32_t code) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(code >> (8u * i));
}

static int fetch(void *ctx, uint64_t address, uint8_t *dst, size_t size) {
    if (address < 0x1000 || address >= 0x1010 || size > 0x1010 - address) return 0;
    memcpy(dst, (const uint8_t *)ctx + (size_t)(address - 0x1000), size);
    return 1;
}

int main(int argc, char **argv) {
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--require"))) return 2;
    mp_native *native = mp_native_create();
    if (!native) {
        printf("native JIT unavailable (%s); interpreter only, not a native JIT pass\n",
               mp_native_unavailable_reason());
        return argc == 2 ? 1 : 0;
    }
    /* Original arithmetic blocks only. Alternate byte contents at the same
       guest virtual address to exercise replacement, not PC-only reuse. */
    int rc = 1;
    for (unsigned x = 0; x < 128; ++x) {
        uint8_t code[16];
        word(code, 0x91000000u | ((11u + x / 3u % 13u) << 10)); /* ADD X0,X0,#imm */
        word(code + 4, 0xd10043ffu); /* SUB SP,SP,#16 */
        word(code + 8, 0xb9000000u); /* Outside the arithmetic subset. */
        word(code + 12, 0xd65f03c0u);
        mp_cpu interp = {.x = {UINT64_MAX - x}, .sp = 4096, .pc = 0x1000,
                         .nzcv = 0xa0000000u, .tpidr_el0 = 0x9900};
        mp_cpu accel = interp;
        if (mp_cpu_run_mapped(&interp, 4, fetch, NULL, NULL, code) != MP_CPU_FAULT ||
            mp_cpu_run_mapped_with_backend(&accel, 4, fetch, NULL, NULL, code,
                                           mp_native_backend, native) != MP_CPU_FAULT ||
            memcmp(accel.x, interp.x, sizeof accel.x) ||
            accel.sp != interp.sp || accel.pc != interp.pc ||
            accel.nzcv != interp.nzcv || accel.tpidr_el0 != interp.tpidr_el0 ||
            mp_native_run_count(native) != (uint64_t)x + 1)
            goto done;
        if (mp_native_backend(native, &accel, code + 8, 4)) goto done;
    }
    static const uint32_t rejected[] = {0xd4001001u, 0xf9400001u, 0xf9000001u, 0xd65f03c0u};
    for (size_t i = 0; i < sizeof rejected / sizeof *rejected; ++i) {
        uint8_t pair[8];
        word(pair, 0x91002c00u); /* Cache key prefix matches a previously accepted block. */
        word(pair + 4, rejected[i]);
        mp_cpu untouched = {.x = {42}, .sp = 8192, .pc = 0x1000};
        if (mp_native_backend(native, &untouched, pair, sizeof pair) ||
            untouched.x[0] != 42 || untouched.sp != 8192 || untouched.pc != 0x1000 ||
            mp_native_run_count(native) != 128)
            goto done;
    }
    puts("PASS: 128 live native ARM64 blocks agreed with the interpreter; guest stores were rejected");
    rc = 0;
done:
    mp_native_destroy(native);
    return rc;
}
