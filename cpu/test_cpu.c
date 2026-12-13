#include "mp_cpu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define LE(w) (uint8_t)(w), (uint8_t)((w) >> 8), (uint8_t)((w) >> 16), (uint8_t)((w) >> 24)
#define VA UINT64_C(0x100000200)

static const uint8_t math[] = {
    LE(0xd2800020u), /* movz x0, #1 */
    LE(0x92800001u), /* movn x1, #0 */
    LE(0x8b000022u), /* add x2, x1, x0 */
    LE(0x4b000043u), /* sub w3, w2, w0 */
    LE(0xaa0103e4u), /* mov x4, x1 */
    LE(0x2a0103e5u), /* mov w5, w1 */
    LE(0xf2e24680u), /* movk x0, #0x1234, lsl #48 */
    LE(0x72a00024u), /* movk w4, #1, lsl #16 */
    LE(0x914007ffu), /* add sp, sp, #1, lsl #12 */
    LE(0xd10007e6u), /* sub x6, sp, #1 */
    LE(0xd280001fu), /* movz xzr, #0 */
    LE(0x8b1f03e7u), /* add x7, xzr, xzr */
    LE(0x2a1f03e8u), /* mov w8, wzr */
    LE(0xd503201fu), /* nop */
    /* Clang AArch64 encodings, also exercised by the linked QEMU leaf. */
    LE(0x8a040009u), /* and x9, x0, x4 */
    LE(0x0a01000au), /* and w10, w0, w1 */
    LE(0xaa04000bu), /* orr x11, x0, x4 */
    LE(0x2a04000cu), /* orr w12, w0, w4 */
    LE(0xca01000du), /* eor x13, x0, x1 */
    LE(0x4a01000eu), /* eor w14, w0, w1 */
    LE(0x8a0103efu), /* and x15, xzr, x1 */
    LE(0x0a1f0030u), /* and w16, w1, wzr */
    LE(0xaa1f0011u), /* orr x17, x0, xzr */
    LE(0x4a0103f2u), /* eor w18, wzr, w1 */
    LE(0xca04001fu), /* eor xzr, x0, x4 */
    LE(0x0a01003fu), /* and wzr, w1, w1 */
    LE(0x8a00fc33u), /* and x19, x1, x0, lsl #63 */
    LE(0x0a007c34u), /* and w20, w1, w0, lsl #31 */
    LE(0xaa0083f5u), /* orr x21, xzr, x0, lsl #32 (not MOV) */
    LE(0x2a0043f6u), /* orr w22, wzr, w0, lsl #16 (not MOV) */
    LE(0xca01fc37u), /* eor x23, x1, x1, lsl #63 */
    LE(0x4a017c38u), /* eor w24, w1, w1, lsl #31 */
    LE(0x4a1f7c19u), /* eor w25, w0, wzr, lsl #31 */
    LE(0xaa01fc1fu), /* orr xzr, x0, x1, lsl #63 */
    LE(0x0a0007fau), /* and w26, wzr, w0, lsl #1 */
    LE(0xaa1532b5u), /* orr x21, x21, x21, lsl #12 */
    LE(0x2a1616d6u), /* orr w22, w22, w22, lsl #5 */
    LE(0x8b000cdbu), /* add x27,x6,x0,lsl #3 */
    LE(0x4b007c1cu), /* sub w28,w0,w0,lsl #31 */
    LE(0x8b00fffdu), /* add x29,xzr,x0,lsl #63 */
    LE(0xcb00ffbeu), /* sub x30,x29,x0,lsl #63 */
    LE(0x0b007c1fu)  /* add wzr,w0,w0,lsl #31 */
};

static const uint8_t fields[] = {
    LE(0xd373f80fu), /* ubfx x15,x0,#51,#12 */
    LE(0xd364fc30u), /* lsr x16,x1,#36 */
    LE(0x53010007u), /* lsl w7,w0,#31 */
    LE(0x531c7c28u), /* lsr w8,w1,#28 */
    LE(0xd3607ce7u), /* lsl x7,x7,#32 */
    LE(0xd373f81fu), /* ubfx xzr,x0,#51,#12 */
    LE(0xd3403ffcu), /* ubfx x28,xzr,#0,#16 */
    LE(0x8b204823u), /* add x3,x1,w0,uxtw #2 */
    LE(0xcb214fe4u), /* sub x4,sp,w1,uxtw #3 */
    LE(0x8b2153ffu), /* add sp,sp,w1,uxtw #4 */
    LE(0x8b3e4bf2u), /* add x18,sp,w30,uxtw #2 */
    LE(0xcb3f409fu), /* sub sp,x4,wzr,uxtw */
    LE(0x1b037c29u), /* mul w9,w1,w3 */
    LE(0x9b017c0au), /* mul x10,x0,x1 */
    LE(0x9b1f7c21u), /* mul x1,x1,xzr */
    LE(0x9b007c1fu)  /* mul xzr,x0,x0 */
};

static void check_arithmetic(void)
{
    mp_cpu c = {.sp = 16, .pc = VA, .nzcv = 0xb0000000};
    for (size_t i = 9; i <= 26; ++i) c.x[i] = UINT64_MAX;
    c.x[7] = c.x[8] = UINT64_MAX;
    assert(mp_cpu_run(&c, math, sizeof math, VA, sizeof math / 4) == MP_CPU_LIMIT);
    assert(c.pc == VA + sizeof math);
    assert(c.x[0] == UINT64_C(0x1234000000000001));
    assert(c.x[1] == UINT64_MAX && c.x[2] == 0);
    assert(c.x[3] == UINT32_MAX && c.x[4] == 0x1ffff);
    assert(c.x[5] == UINT32_MAX && c.x[6] == 4111 && c.sp == 4112);
    assert(c.x[7] == 0 && c.x[8] == 0);
    assert(c.x[9] == 1 && c.x[10] == 1);
    assert(c.x[11] == UINT64_C(0x123400000001ffff) && c.x[12] == 0x1ffff);
    assert(c.x[13] == ~c.x[0] && c.x[14] == 0xfffffffe);
    assert(!c.x[15] && !c.x[16] && c.x[17] == c.x[0] && c.x[18] == UINT32_MAX);
    assert(c.x[19] == UINT64_C(0x8000000000000000) && c.x[20] == 0x80000000);
    assert(c.x[21] == UINT64_C(0x100100000000) && c.x[22] == 0x210000);
    assert(c.x[23] == UINT64_C(0x7fffffffffffffff) && c.x[24] == 0x7fffffff);
    assert(c.x[25] == 1 && !c.x[26]);
    assert(c.x[27] == UINT64_C(0x91a0000000001017) && c.x[28] == 0x80000001u);
    assert(c.x[29] == UINT64_C(0x8000000000000000) && !c.x[30] && c.sp == 4112);
    assert(mp_cpu_run(&c, fields, sizeof fields, c.pc, sizeof fields / 4) == MP_CPU_LIMIT);
    assert(c.x[7] == UINT64_C(0x8000000000000000) && c.x[8] == 15);
    assert(c.x[15] == 0x246 && c.x[16] == 0xfffffff && !c.x[28]);
    assert(c.x[3] == 3 && c.x[4] == 4112 - (UINT64_C(0xffffffff) << 3));
    assert(c.x[18] == 4112 + (UINT64_C(0xffffffff) << 4) && c.sp == c.x[4]);
    assert(c.x[9] == 0xfffffffdu && c.x[10] == UINT64_C(0xedcbffffffffffff) && !c.x[1]);
    assert(c.nzcv == 0xb0000000);
}

static int backend(void *ctx, mp_cpu *state, const uint8_t *text, size_t size)
{
    int *calls = ctx;
    ++*calls;
    assert(size == 4 && text[0] == 0x20 && text[3] == 0xd2);
    state->pc = UINT64_MAX; /* PC is owned by the engine. */
    state->nzcv = UINT32_MAX; /* The arithmetic backend cannot set flags. */
    state->tpidr_el0 = UINT64_MAX; /* Nor change guest thread state. */
    if (*calls == 1) {
        state->x[1] = 42;  /* Discard partial writes on fallback. */
        return 0;
    }
    state->x[0] = 1;
    return 1;
}

static void check_execution(void)
{
    const uint8_t text[] = {
        LE(0xd2800020u), LE(0xd4001001u), LE(0xd65f03c0u)
    };
    mp_cpu c = {.pc = VA, .tpidr_el0 = 42};
    int calls = 0;
    for (int i = 0; i < 2; ++i) {
        c.pc = VA; c.x[0] = 0;
        assert(mp_cpu_run_with_backend(&c, text, sizeof text, VA, 3, backend, &calls) == MP_CPU_SVC);
        assert(c.pc == VA + 8 && c.x[0] == 1 && c.x[1] == 0 && !c.nzcv);
        assert(c.tpidr_el0 == 42);
        assert(mp_cpu_run(&c, text, sizeof text, VA, 1) == MP_CPU_EXIT);
    }
    assert(calls == 2);
    c.pc = VA;
    assert(mp_cpu_run(&c, text, sizeof text, VA, 0) == MP_CPU_LIMIT);
    assert(c.pc == VA);

    const uint8_t loop[] = {
        LE(0xd2800060u), /* movz x0, #3 */
        LE(0xd1000400u), /* sub x0, x0, #1 */
        LE(0xb5ffffe0u), /* cbnz x0, -4 */
        LE(0x34000040u), /* cbz w0, +8 */
        LE(0x00000000u), /* unknown; skipped */
        LE(0x14000002u), /* b +8 */
        LE(0x00000000u), /* unknown; skipped */
        LE(0xd65f03c0u)
    };
    assert(mp_cpu_run(&c, loop, sizeof loop, VA, 3) == MP_CPU_LIMIT);
    assert(c.pc == VA + 4 && c.x[0] == 2);
    assert(mp_cpu_run(&c, loop, sizeof loop, VA, 7) == MP_CPU_EXIT);
    assert(c.pc == VA + 28 && c.x[0] == 0);
    c.x[30] = VA + 16;
    assert(mp_cpu_run(&c, loop, sizeof loop, VA, 2) == MP_CPU_UNSUPPORTED);
    assert(c.pc == VA + 16);
}

static void check_bounds(void)
{
    const uint8_t text[] = {
        LE(0x17ffffffu), /* b -4 */
        LE(0x52c00000u), /* invalid 32-bit movz shift */
        LE(0xd4000001u), /* svc #0 is not a MacPad trap */
        LE(0x14000000u)  /* b . */
    };
    mp_cpu c = {.pc = VA};
    assert(mp_cpu_run(NULL, text, sizeof text, VA, 3) == MP_CPU_FAULT);
    assert(mp_cpu_run(&c, NULL, sizeof text, VA, 3) == MP_CPU_FAULT);
    assert(mp_cpu_run(&c, text, 3, VA, 3) == MP_CPU_FAULT);
    assert(mp_cpu_run(&c, text, sizeof text, UINT64_MAX - 3, 3) == MP_CPU_FAULT);
    assert(mp_cpu_run(&c, text, sizeof text, VA, 2) == MP_CPU_FAULT);
    assert(c.pc == VA - 4);
    c.pc = VA + 1;
    assert(mp_cpu_run(&c, text, sizeof text, VA, 1) == MP_CPU_FAULT);
    c.pc = VA + 4;
    assert(mp_cpu_run(&c, text, sizeof text, VA, 1) == MP_CPU_UNSUPPORTED);
    c.pc = VA + 8;
    assert(mp_cpu_run(&c, text, sizeof text, VA, 1) == MP_CPU_UNSUPPORTED);
    c.pc = VA + 12;
    assert(mp_cpu_run(&c, text, sizeof text, VA, 900) == MP_CPU_LIMIT);
    assert(c.pc == VA + 12);
}

static void check_emitter(void)
{
    const uint8_t svc[] = {LE(0xd503201fu), LE(0xd4001001u)};
    const uint8_t expected[] = {
        LE(0xd503245fu), LE(0xd2800029u), LE(0xf9000009u), LE(0xd65f03c0u)
    };
    uint8_t out[1024] = {0};
    size_t need = mp_cpu_emit_arm64(math, sizeof math, NULL, 0);
    assert(need > sizeof expected && need <= sizeof out);
    assert(mp_cpu_emit_arm64(math, sizeof math, out, need - 1) == 0);
    assert(mp_cpu_emit_arm64(svc, sizeof svc, out, sizeof out) == 0);
    assert(mp_cpu_emit_arm64(math, 3, out, sizeof out) == 0);
    assert(mp_cpu_emit_arm64(NULL, 4, out, sizeof out) == 0);
    for (size_t i = 0; i < sizeof out; ++i) assert(out[i] == 0);
    assert(mp_cpu_emit_arm64(math, 4, out, sizeof out) == sizeof expected);
    assert(memcmp(out, expected, sizeof expected) == 0);
    assert(mp_cpu_emit_arm64(math, sizeof math, out, need) == need);
}

static void check_ubfm(void)
{
    /* Every sf:N:immr:imms. The oracle routes each input bit individually. */
    unsigned accepted = 0;
    for (uint32_t i = 0; i < 16384; ++i) {
        const unsigned bits = (i & 8192) ? 64 : 32;
        const unsigned r = (i >> 6) & 63, s = i & 63;
        const int valid = ((i >> 12) & 1) == (bits == 64) && r < bits && s < bits;
        const uint32_t w = 0x53000000u | ((i >> 13) << 31) | ((i & 8191) << 10);
        const uint8_t text[] = {LE(w)}; /* Rd aliases Rn. */
        const uint64_t input = UINT64_C(0xf7849acd0123ef65);
        mp_cpu c = {.pc = VA, .sp = 16, .x = {input}, .nzcv = 0x50000000};
        assert(mp_cpu_run(&c, text, sizeof text, VA, 1) ==
               (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
        assert(c.sp == 16 && c.nzcv == 0x50000000 && c.pc == VA + (valid ? 4 : 0));
        uint8_t out[20] = {0};
        const size_t emitted = mp_cpu_emit_arm64(text, sizeof text, out, sizeof out);
        if (!valid) {
            assert(c.x[0] == input && !emitted);
            for (size_t j = 0; j < sizeof out; ++j) assert(!out[j]);
            continue;
        }
        ++accepted;
        uint64_t expected = 0;
        for (unsigned src = r <= s ? r : 0; src <= s; ++src)
            if ((input >> src) & 1)
                expected |= UINT64_C(1) << ((src + bits - r) % bits);
        assert(c.x[0] == expected && emitted == sizeof out);
        const uint8_t rewritten[] = {LE(w | (9u << 5) | 9u)};
        assert(!memcmp(out + 8, rewritten, sizeof rewritten));
    }
    assert(accepted == 5120);

    const uint32_t rejected[] = {0x93400000, 0x33000000, 0xf3400000}; /* SBFM, BFM, reserved */
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        const uint8_t text[] = {LE(rejected[i])};
        mp_cpu c = {.pc = VA};
        assert(mp_cpu_run(&c, text, sizeof text, VA, 1) == MP_CPU_UNSUPPORTED);
        assert(mp_cpu_emit_arm64(text, sizeof text, NULL, 0) == 0);
    }
}

static void check_shifted_arithmetic(void)
{
    /* Exhaust sf/op/S, shift type, extended-register bit and imm6. */
    for (uint32_t op = 0; op < 8; ++op) {
        for (uint32_t modifier = 0; modifier < 512; ++modifier) {
            const uint32_t w = 0x0b010001u | (op << 29) | ((modifier >> 6) << 21)
                             | ((modifier & 63) << 10); /* Rd aliases Rm */
            const uint8_t code[] = {LE(w)};
            const int uxtw = op >= 4 && modifier >= 0x50 && modifier <= 0x54;
            const int valid = !(op & 1) && (uxtw || modifier < (op < 4 ? 32u : 64u));
            const uint64_t a = UINT64_C(0xfeda98babba47ccc), b = UINT64_C(0xf1234567ee133359);
            mp_cpu c = {.pc = VA, .sp = 16, .nzcv = 0x60000000, .x = {a, b}};
            assert(mp_cpu_run(&c, code, sizeof code, VA, 1) ==
                   (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
            assert(c.pc == VA + (valid ? 4 : 0) && c.sp == 16 && c.nzcv == 0x60000000);
            uint8_t out[24] = {0};
            const size_t bytes = mp_cpu_emit_arm64(code, sizeof code, out, sizeof out);
            if (!valid) {
                assert(!bytes && c.x[1] == b);
                for (size_t i = 0; i < sizeof out; ++i) assert(!out[i]);
                continue;
            }
            const uint64_t rhs = uxtw ? (b & UINT32_MAX) * (UINT64_C(1) << (modifier - 0x50))
                                      : b * (UINT64_C(1) << modifier);
            const uint64_t result = op & 2 ? a - rhs : a + rhs;
            assert(c.x[0] == a && c.x[1] == (op < 4 ? (uint32_t)result : result));
            /* Preserve the validated extension, shift, width and operation. */
            const uint32_t rhs_bits = uxtw ? 0x00204000u | ((modifier - 0x50) << 10)
                                           : modifier << 10;
            const uint8_t rewritten[] = {LE(0x0b0a0129u | (op << 29) | rhs_bits)};
            assert(bytes == sizeof out && !memcmp(out + 12, rewritten, sizeof rewritten));
        }
    }
}

static void check_multiply(void)
{
    /* Require Ra=ZR, op54=op31=o0=0. Reject MADD/MSUB, widening/high
       products and reserved neighbors without emitting even a prefix. */
    for (uint32_t top = 0; top < 8; ++top)
        for (uint32_t op = 0; op < 8; ++op)
            for (uint32_t low = 0; low < 64; ++low) {
                const uint32_t w = 0x1b010001u | (top << 29) | (op << 21) | (low << 10);
                const uint8_t code[] = {LE(w)};
                const int valid = !(top & 3) && !op && low == 31;
                const uint64_t a = UINT64_C(0x8000000100000003);
                mp_cpu c = {.pc = VA, .sp = 16, .nzcv = 0x60000000, .x = {a, UINT64_MAX}};
                assert(mp_cpu_run(&c, code, sizeof code, VA, 1) ==
                       (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                assert(c.x[0] == a && c.sp == 16 && c.nzcv == 0x60000000);
                uint8_t out[24] = {0};
                const size_t bytes = mp_cpu_emit_arm64(code, sizeof code, out, sizeof out);
                if (valid) {
                    const uint8_t rewritten[] = {LE(0x1b0a7d29u | (top << 29))};
                    assert(c.pc == VA + 4 && c.x[1] == (top ? 0 - a : 0xfffffffdu));
                    assert(bytes == sizeof out && !memcmp(out + 12, rewritten, sizeof rewritten));
                } else {
                    assert(c.pc == VA && c.x[1] == UINT64_MAX && !bytes);
                    for (size_t i = 0; i < sizeof out; ++i) assert(!out[i]);
                }
            }
}

static void check_logical_encodings(void)
{
    /* All sf/opc, shift-type, N and imm6 combinations, including reserved
       32-bit shifts and the ORR-from-ZR alias. 288 forms per Rn pass. */
    for (unsigned n = 0; n <= 31; n += 31) {
        for (uint32_t op = 0; op < 8; ++op) {
            for (uint32_t modifier = 0; modifier < 512; ++modifier) {
                const uint32_t w = 0x0a010000u | (op << 29) | ((modifier >> 6) << 21)
                                 | ((modifier & 63) << 10) | (n << 5);
                const uint8_t code[] = {LE(0xd503201fu), LE(w)};
                const int valid = modifier < (op < 4 ? 32u : 64u) && (op & 3) != 3;
                mp_cpu c = {.pc = VA, .x = {1, 2}, .sp = 16, .nzcv = 0x60000000};
                assert(mp_cpu_run(&c, code, sizeof code, VA, 2) ==
                       (valid ? MP_CPU_LIMIT : MP_CPU_UNSUPPORTED));
                assert(c.pc == VA + (valid ? 8 : 4) && c.sp == 16 && c.nzcv == 0x60000000);
                uint8_t out[24] = {0};
                assert((mp_cpu_emit_arm64(code, sizeof code, out, sizeof out) != 0) == valid);
                if (!valid) {
                    assert(c.x[0] == 1 && c.x[1] == 2);
                    for (size_t k = 0; k < sizeof out; ++k) assert(!out[k]);
                }
            }
        }
    }

    /* Guest x30/x18/x1 must be bank offsets, not host registers. */
    const uint8_t code[] = {LE(0xca12ffc1u)}; /* eor x1, x30, x18, lsl #63 */
    const uint8_t expected[] = {
        LE(0xd503245fu), LE(0xf9407809u), LE(0xf940480au), /* bti c; ldr x9; ldr x10 */
        LE(0xca0afd29u), LE(0xf9000409u), LE(0xd65f03c0u)  /* eor x9,x9,x10,lsl #63; str x9; ret */
    };
    uint8_t out[sizeof expected];
    assert(mp_cpu_emit_arm64(code, sizeof code, out, sizeof out) == sizeof expected);
    assert(!memcmp(out, expected, sizeof expected));
}

/* Optional differential test. Emit a regular assembly file; the linker,
   not the process under test, constructs the executable text section. */
static void assembly_oracle(void)
{
    mp_cpu c = { .pc = VA };
    uint8_t generated[1024], block[sizeof math + sizeof fields];
    memcpy(block, math, sizeof math);
    memcpy(block + sizeof math, fields, sizeof fields);
    size_t n = mp_cpu_emit_arm64(block, sizeof block, generated, sizeof generated);
    assert(n != 0);
    assert(mp_cpu_run(&c, block, sizeof block, VA, sizeof block / 4) == MP_CPU_LIMIT);
    puts(".text\n.global _start\n_start:\n"
         "  adr x0, bank\n  bl block\n  adr x0, bank\n  adr x1, expected\n"
         "  mov x2, #32\n1: ldr x3, [x0], #8\n  ldr x4, [x1], #8\n"
         "  cmp x3, x4\n  b.ne fail\n  subs x2, x2, #1\n  b.ne 1b\n"
         "  mov x0, #0\n  b done\nfail: mov x0, #1\ndone: mov x8, #93\n  svc #0\nblock:");
    for (size_t i = 0; i < n; ++i) printf(".byte 0x%02x\n", (unsigned)generated[i]);
    printf(".data\n.balign 8\nbank: .zero %zu\nexpected:\n", sizeof(mp_cpu));
    for (size_t i = 0; i < 31; ++i)
        printf(".quad 0x%llx\n", (unsigned long long)c.x[i]);
    printf(".quad 0x%llx\n", (unsigned long long)c.sp);
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--assembly") == 0) {
        assembly_oracle();
        return 0;
    }
    check_arithmetic();
    check_execution();
    check_bounds();
    check_emitter();
    check_logical_encodings();
    check_shifted_arithmetic();
    check_multiply();
    check_ubfm();
    puts("CPU: 4096 shifted/extended arithmetic, 4096 multiply, 8192 logical and 16384 UBFM encodings, service/resume, budget, bounds, backend, ARM64 emission passed");
    return 0;
}
