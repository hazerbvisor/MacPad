/* Offline differential QA. Emit assembler for the ordinary system linker.
   Never call emitted bytes here, or request executable-memory permissions. */
#include "mp_cpu.h"
#include "mp_jitcache.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "jitverify line %d: %s\n", __LINE__, #expr); \
    exit(1); \
} } while (0)

static uint32_t seed = 0x3cd215a7u;
static uint32_t next(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static uint64_t wide(void) {
    uint64_t top = next();
    return (top << 32) | next();
}

static void word(uint8_t *dest, uint32_t w) {
    for (unsigned i = 0; i < 4; ++i) dest[i] = (uint8_t)(w >> (8 * i));
}

static uint32_t arithmetic(void) {
    const uint32_t width = next() & 0x80000000u;
    const uint32_t d = next() % 32;
    const uint32_t n = next() % 32;
    const uint32_t m = next() % 32;
    const uint32_t shift = next() % (width ? 4 : 2);
    const uint32_t imm = (next() & 65535u) << 5;
    switch (next() % 9) {
    case 0: return width | 0x52800000u | (shift << 21) | imm | d; /* MOVZ */
    case 1: return width | 0x12800000u | (shift << 21) | imm | d; /* MOVN */
    case 2: return width | 0x72800000u | (shift << 21) | imm | d; /* MOVK */
    case 3: return width | 0x2a0003e0u | (m << 16) | d;           /* MOV */
    case 4: return width | 0x0b000000u | (m << 16) | (n << 5) | d;
    case 5: return width | 0x4b000000u | (m << 16) | (n << 5) | d;
    case 6: return width | 0x11000000u | ((next() & 8191u) << 10) | (n << 5) | d;
    case 7: return width | 0x51000000u | ((next() & 8191u) << 10) | (n << 5) | d;
    default: return 0xd503201fu; /* NOP */
    }
}

static void reject_unsupported(void) {
    /* Each invalid test replaces a word in a previously cached valid block. */
    const uint32_t excluded[] = {
        0xd4001001u, 0xd65f03c0u, 0xd61f0000u, 0xd63f0000u, 0x14000001u,
        0x94000001u, 0x54000000u, 0xb4000000u, 0xf9400000u, 0x39000000u,
        0xa9400400u, 0xa9000400u, 0x90000000u, 0xd53bd040u, 0xf100001fu,
        0x52c00000u, 0xffffffffu, 0u
    };
    mp_jitcache_t cache;
    mp_jitcache_init(&cache);
    uint8_t code[12], witness[MP_JITCACHE_MAX_OUTPUT];
    for (size_t i = 0; i < sizeof code; i += 4) word(code + i, 0x91000400u);
    const uint8_t *block;
    const size_t length = mp_jitcache_get(&cache, 0, code, sizeof code, &block);
    CHECK(length && length <= sizeof witness && block);
    memcpy(witness, block, length);
    for (size_t i = 0; i < sizeof excluded / sizeof *excluded; ++i) {
        for (size_t off = 0; off < sizeof code; off += 4) {
            word(code + off, excluded[i]);
            CHECK(!mp_cpu_emit_arm64(code, sizeof code, NULL, 0));
            CHECK(!mp_jitcache_get(&cache, 0, code, sizeof code, &block) && !block);
            word(code + off, 0x91000400u);
            CHECK(mp_jitcache_get(&cache, 0, code, sizeof code, &block) == length);
            CHECK(block && !memcmp(block, witness, length));
        }
    }
    CHECK(cache.rejected == 54 && cache.hits == 54 && cache.misses == 1);
}

/* Emit object bytes as words on little-endian hosts. The comparison includes
   the entire register bank, PC, NZCV, any thread state and two guard words. */
struct bank { uint64_t before; mp_cpu cpu; uint64_t after; };
_Static_assert(sizeof(struct bank) % 8 == 0 && offsetof(struct bank, cpu) == 8,
               "unexpected register bank layout");

static void words(const void *src, size_t size) {
    const uint8_t *p = src;
    CHECK(size % 4 == 0);
    for (size_t i = 0; i < size; i += 4) {
        uint32_t w;
        memcpy(&w, p + i, sizeof w);
        printf(" .long 0x%08" PRIx32 "\n", w);
    }
}

static void address(unsigned reg, const char *name, unsigned id) {
    puts("#ifdef __APPLE__");
    printf(" adrp x%u, L%s%u@PAGE\n add x%u,x%u,L%s%u@PAGEOFF\n",
           reg, name, id, reg, reg, name, id);
    puts("#else");
    printf(" adrp x%u,L%s%u\n add x%u,x%u,:lo12:L%s%u\n",
           reg, name, id, reg, reg, name, id);
    puts("#endif");
}

static void generate_case(mp_jitcache_t *cache, unsigned id, size_t count) {
    uint8_t code[MP_JITCACHE_MAX_INPUT], output[MP_JITCACHE_MAX_OUTPUT];
    struct bank input, expected;
    memset(&input, 0xa5, sizeof input);
    input.before = wide();
    input.after = wide();
    for (size_t i = 0; i < 31; ++i) input.cpu.x[i] = wide();
    input.cpu.sp = wide();
    input.cpu.nzcv = next() & 0xf0000000u;
    input.cpu.pc = UINT64_C(0x100000200);
    memcpy(&expected, &input, sizeof input);
    for (size_t i = 0; i < count; ++i) word(code + 4 * i, arithmetic());
    const size_t n = mp_cpu_emit_arm64(code, count * 4, output, sizeof output);
    CHECK(n && n % 4 == 0);
    const uint8_t *cached;
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(mp_jitcache_get(cache, 1, code, count * 4, &cached) == n);
        CHECK(cached && !memcmp(cached, output, n));
    }
    CHECK(mp_cpu_run(&expected.cpu, code, count * 4, input.cpu.pc, count) == MP_CPU_LIMIT);
    CHECK(expected.cpu.pc == input.cpu.pc + count * 4);
    expected.cpu.pc = input.cpu.pc; /* Dispatch advances PC, not the leaf. */

    address(0, "bank", id);
    printf(" add x0,x0,#8\n bl Lblock%u\n", id);
    address(0, "bank", id);
    address(1, "expect", id);
    printf(" mov w5,#%u\n mov x2,#%zu\nLcmp%u:\n", id, sizeof input / 8, id);
    puts(" ldr x3,[x0],#8\n ldr x4,[x1],#8\n cmp x3,x4\n b.ne Lfail\n subs x2,x2,#1");
    printf(" b.ne Lcmp%u\n b Lnext%u\nLblock%u:\n", id, id, id);
    words(output, n);
    printf(".data\n.balign 8\nLbank%u:\n", id);
    words(&input, sizeof input);
    printf("Lexpect%u:\n", id);
    words(&expected, sizeof expected);
    printf(".text\nLnext%u:\n", id);
}

int main(void) {
    const uint32_t endian = 1;
    CHECK(*(const uint8_t *)&endian == 1);
    reject_unsupported();
    mp_jitcache_t cache;
    mp_jitcache_init(&cache);
    puts(".text\n.balign 4\n#ifdef __APPLE__\n.globl _main\n_main:\n"
         " stp x29,x30,[sp,#-16]!\n mov x29,sp\n#else\n.global _start\n_start:\n#endif");
    for (unsigned i = 0; i < 128; ++i) generate_case(&cache, i + 1, i % 64 + 1);
    puts(" mov w0,#0\n b Ldone\nLfail:\n mov w0,w5\nLdone:\n#ifdef __APPLE__\n"
         " ldp x29,x30,[sp],#16\n ret\n#else\n mov x8,#93\n svc #0\n#endif");
    CHECK(!ferror(stdout));
    return 0;
}
