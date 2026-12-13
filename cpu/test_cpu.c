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
    LE(0xd503201fu)  /* nop */
};

static void check_arithmetic(void)
{
    mp_cpu c = {.sp = 16, .pc = VA};
    c.x[7] = c.x[8] = UINT64_MAX;
    assert(mp_cpu_run(&c, math, sizeof math, VA, sizeof math / 4) == MP_CPU_LIMIT);
    assert(c.pc == VA + sizeof math);
    assert(c.x[0] == UINT64_C(0x1234000000000001));
    assert(c.x[1] == UINT64_MAX && c.x[2] == 0);
    assert(c.x[3] == UINT32_MAX && c.x[4] == 0x1ffff);
    assert(c.x[5] == UINT32_MAX && c.x[6] == 4111 && c.sp == 4112);
    assert(c.x[7] == 0 && c.x[8] == 0);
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

/* Optional differential test. Emit a regular assembly file; the linker,
   not the process under test, constructs the executable text section. */
static void assembly_oracle(void)
{
    mp_cpu c = { .pc = VA };
    uint8_t generated[1024];
    size_t n = mp_cpu_emit_arm64(math, sizeof math, generated, sizeof generated);
    assert(n != 0);
    assert(mp_cpu_run(&c, math, sizeof math, VA, sizeof math / 4) == MP_CPU_LIMIT);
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
    puts("CPU: arithmetic, service/resume, budget, bounds, backend, ARM64 emission passed");
    return 0;
}
