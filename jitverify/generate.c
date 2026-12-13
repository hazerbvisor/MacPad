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

static uint32_t logical(void) {
    const uint32_t width = next() & 0x80000000u;
    const uint32_t registers = next() & 0x001f03ffu;
    return width | 0x0a000000u | ((next() % 3u) << 29) | registers;
}

static void reject_unsupported(void) {
    /* Each invalid test replaces a word in a previously cached valid block. */
    const uint32_t excluded[] = {
        0xd4001001u, 0xd65f03c0u, 0xd61f0000u, 0xd63f0000u, 0x14000001u,
        0x94000001u, 0x54000000u, 0xb4000000u, 0xf9400000u, 0x39000000u,
        0xa9400400u, 0xa9000400u, 0x90000000u, 0xd53bd040u, 0xf100001fu,
        0x52c00000u, 0xffffffffu, 0u,
        0xea0700c6u, 0x6a0700dfu, /* ANDS, TST */
        0x0a2700c6u, 0xea2700c6u, 0xaa2700c6u, 0x4a2700c6u, /* BIC/S, ORN, EON */
        0x0a4704c6u, 0xaa4700c6u, 0xca8700c6u, 0x0ac700c6u, /* LSR #1, LSR/ASR/ROR #0 */
        0xd2401cc6u, /* EOR immediate */
        0x0a0780c6u, 0x2a0483e4u, 0x4a01fca5u /* Reserved W shifts: AND/ORR #32, EOR #63 */
    };
    mp_jitcache_t cache;
    mp_jitcache_init(&cache);
    uint8_t code[12], witness[MP_JITCACHE_MAX_OUTPUT];
    for (size_t i = 0; i < sizeof code; i += 4) word(code + i, 0x91000400u);
    const uint8_t *block;
    const size_t length = mp_jitcache_get(&cache, 0, code, sizeof code, &block);
    CHECK(length && length <= sizeof witness && block);
    memcpy(witness, block, length);
    uint8_t rejected[MP_JITCACHE_MAX_OUTPUT];
    memset(rejected, 0x5a, sizeof rejected);
    for (size_t i = 0; i < sizeof excluded / sizeof *excluded; ++i) {
        for (size_t off = 0; off < sizeof code; off += 4) {
            word(code + off, excluded[i]);
            CHECK(!mp_cpu_emit_arm64(code, sizeof code, NULL, 0));
            CHECK(!mp_cpu_emit_arm64(code, sizeof code, rejected, sizeof rejected));
            for (size_t j = 0; j < sizeof rejected; ++j) CHECK(rejected[j] == 0x5a);
            CHECK(!mp_jitcache_get(&cache, 0, code, sizeof code, &block) && !block);
            word(code + off, 0x91000400u);
            CHECK(mp_jitcache_get(&cache, 0, code, sizeof code, &block) == length);
            CHECK(block && !memcmp(block, witness, length));
        }
    }
    CHECK(cache.rejected == 96 && cache.hits == 96 && cache.misses == 1);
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

/* Independent single-instruction answers, not derived from decode/interpret.
   For Rd=31, check SP even if the result should be discarded (ZR). */
#define INITIAL_SP UINT64_C(0x12345678fffff000)
struct edge { uint32_t op; uint64_t answer; };
static const struct edge edges[] = {
    {0x8b010000, 0},                           /* add x0,x0,x1 */
    {0xcb010041, UINT64_MAX},                  /* sub x1,x2,x1 */
    {0x0b010000, 0},                           /* add w0,w0,w1 */
    {0x4b010042, UINT32_MAX},                  /* sub w2,w2,w1 */
    {0x8b010063, UINT64_C(0x8000000000000000)}, /* add x3,x3,x1 */
    {0x4b0100a5, 0x7fffffff},                  /* sub w5,w5,w1 */
    {0xcb0103e6, UINT64_MAX},                  /* sub x6,xzr,x1 */
    {0x0b0403e7, 0x89abcdef},                  /* add w7,wzr,w4 */
    {0xcb1f0088, UINT64_C(0x0123456789abcdef)}, /* sub x8,x4,xzr */
    {0x8b1f03e9, 0},                           /* add x9,xzr,xzr */
    {0x2a1f03fe, 0},                           /* mov w30,wzr */
    {0xaa0403ff, INITIAL_SP},                  /* mov xzr,x4 */
    {0x8b01007f, INITIAL_SP},                  /* add xzr,x3,x1 */
    {0x4b01009f, INITIAL_SP},                  /* sub wzr,w4,w1 */
    {0xf2f5555f, INITIAL_SP},                  /* movk xzr,#0xaaaa,lsl #48 */
    {0x52a4445f, INITIAL_SP},                  /* movz wzr,#0x2222,lsl #16 */
    {0x917fffec, UINT64_C(0x1234567900ffe000)}, /* add x12,sp,#4095,lsl #12 */
    {0x517fffed, 0xff000000},                  /* sub w13,wsp,#4095,lsl #12 */
    {0x913fffff, UINT64_C(0x12345678ffffffff)}, /* add sp,sp,#4095 */
    {0x114007ff, 0},                           /* add wsp,wsp,#1,lsl #12 */
    {0xd100045f, UINT64_MAX},                  /* sub sp,x2,#1 */
    {0x5100045f, UINT32_MAX},                  /* sub wsp,w2,#1 */
    {0xf29fdb84, UINT64_C(0x0123456789abfedc)}, /* movk x4,#0xfedc */
    {0xf2a00004, UINT64_C(0x012345670000cdef)}, /* movk x4,#0,lsl #16 */
    {0xf2d579a4, UINT64_C(0x0123abcd89abcdef)}, /* movk x4,#0xabcd,lsl #32 */
    {0xf2f00004, UINT64_C(0x8000456789abcdef)}, /* movk x4,#0x8000,lsl #48 */
    {0x729fe004, 0x89abff00},                  /* movk w4,#0xff00 */
    {0x72a8ace4, 0x4567cdef},                  /* movk w4,#0x4567,lsl #16 */
    {0x92fffffe, UINT64_C(0x0000ffffffffffff)}, /* movn x30,#0xffff,lsl #48 */
    {0xd2fffffd, UINT64_C(0xffff000000000000)}, /* movz x29,#0xffff,lsl #48 */
    {0x12b579b3, 0x5432ffff},                  /* movn w19,#0xabcd,lsl #16 */
    {0x52bfdb94, 0xfedc0000},                  /* movz w20,#0xfedc,lsl #16 */

    /* x6=0xcccc... and x7=0xaaaa... exercise 00, 01, 10, 11 in every
       nibble. Alias the destination with each source and check all ZR roles. */
    {0x8a0700c6, UINT64_C(0x8888888888888888)}, /* and x6,x6,x7 */
    {0x8a0703e8, 0},                           /* and x8,xzr,x7 */
    {0x8a1f00c9, 0},                           /* and x9,x6,xzr */
    {0x8a0700df, INITIAL_SP},                  /* and xzr,x6,x7 */
    {0x0a0700c7, 0x88888888},                  /* and w7,w6,w7 */
    {0x0a0703e8, 0},                           /* and w8,wzr,w7 */
    {0x0a1f00c9, 0},                           /* and w9,w6,wzr */
    {0x0a0700df, INITIAL_SP},                  /* and wzr,w6,w7 */
    {0xaa0700c6, UINT64_C(0xeeeeeeeeeeeeeeee)}, /* orr x6,x6,x7 */
    {0xaa0703e8, UINT64_C(0xaaaaaaaaaaaaaaaa)}, /* orr x8,xzr,x7 (mov) */
    {0xaa1f00c9, UINT64_C(0xcccccccccccccccc)}, /* orr x9,x6,xzr */
    {0xaa0700df, INITIAL_SP},                  /* orr xzr,x6,x7 */
    {0x2a0700c7, 0xeeeeeeee},                  /* orr w7,w6,w7 */
    {0x2a0703e8, 0xaaaaaaaa},                  /* orr w8,wzr,w7 (mov) */
    {0x2a1f00c9, 0xcccccccc},                  /* orr w9,w6,wzr */
    {0x2a0700df, INITIAL_SP},                  /* orr wzr,w6,w7 */
    {0xca0700c6, UINT64_C(0x6666666666666666)}, /* eor x6,x6,x7 */
    {0xca0703e8, UINT64_C(0xaaaaaaaaaaaaaaaa)}, /* eor x8,xzr,x7 */
    {0xca1f00c9, UINT64_C(0xcccccccccccccccc)}, /* eor x9,x6,xzr */
    {0xca0700df, INITIAL_SP},                  /* eor xzr,x6,x7 */
    {0x4a0700c7, 0x66666666},                  /* eor w7,w6,w7 */
    {0x4a0703e8, 0xaaaaaaaa},                  /* eor w8,wzr,w7 */
    {0x4a1f00c9, 0xcccccccc},                  /* eor w9,w6,wzr */
    {0x4a0700df, INITIAL_SP},                  /* eor wzr,w6,w7 */
};

/* Maximum shift, source/destination overlap, 32-bit clearing of high bits,
   discarded results and the boundary between halves of the X register. */
static const struct edge lsl_edges[] = {
    {0x8a01fc00, UINT64_C(0x8000000000000000)}, /* and x0,x0,x1,lsl #63 */
    {0xaa01ffe1, UINT64_C(0x8000000000000000)}, /* orr x1,xzr,x1,lsl #63 */
    {0xca01fca5, 0x80000000},                  /* eor x5,x5,x1,lsl #63 */
    {0x0a017c00, 0x80000000},                  /* and w0,w0,w1,lsl #31 */
    {0x2a047fe4, 0x80000000},                  /* orr w4,wzr,w4,lsl #31 */
    {0x4a017ca5, 0},                           /* eor w5,w5,w1,lsl #31 */
    {0xaa1ffc84, UINT64_C(0x0123456789abcdef)}, /* orr x4,x4,xzr,lsl #63 */
    {0x4a1f7c84, 0x89abcdef},                  /* eor w4,w4,wzr,lsl #31 */
    {0x8a01fc1f, INITIAL_SP},                  /* and xzr,x0,x1,lsl #63 */
    {0x2a017fff, INITIAL_SP},                  /* orr wzr,wzr,w1,lsl #31 */
    {0x0a0704c6, 0x44444444},                  /* and w6,w6,w7,lsl #1 */
    {0xca048084, UINT64_C(0x8888888889abcdef)}, /* eor x4,x4,x4,lsl #32 */
};

static void generate_case(mp_jitcache_t *cache, unsigned id, size_t count,
                          const struct edge *edge, size_t logical_stride) {
    uint8_t code[MP_JITCACHE_MAX_INPUT], output[MP_JITCACHE_MAX_OUTPUT];
    struct bank input, expected;
    memset(&input, 0xa5, sizeof input);
    input.before = wide();
    input.after = wide();
    for (size_t i = 0; i < 31; ++i) input.cpu.x[i] = wide();
    input.cpu.sp = wide();
    input.cpu.nzcv = next() & 0xf0000000u;
    input.cpu.pc = UINT64_C(0x100000200);
    if (edge) {
        CHECK(count && count <= sizeof code / 4);
        input.cpu.x[0] = UINT64_MAX;
        input.cpu.x[1] = 1;
        input.cpu.x[2] = 0;
        input.cpu.x[3] = INT64_MAX;
        input.cpu.x[4] = UINT64_C(0x0123456789abcdef);
        input.cpu.x[5] = UINT64_C(0x8000000080000000);
        input.cpu.x[6] = UINT64_C(0xcccccccccccccccc);
        input.cpu.x[7] = UINT64_C(0xaaaaaaaaaaaaaaaa);
        input.cpu.nzcv = 0xf0000000u;
        input.cpu.sp = INITIAL_SP;
        for (size_t i = 0; i < count; ++i) word(code + 4 * i, edge[i].op);
    } else {
        if (logical_stride) input.cpu.nzcv = (id & 15u) << 28;
        for (size_t i = 0; i < count; ++i)
            word(code + 4 * i, logical_stride && !(i % logical_stride) ? logical() : arithmetic());
    }
    memcpy(&expected, &input, sizeof input);
    const size_t n = mp_cpu_emit_arm64(code, count * 4, output, sizeof output);
    CHECK(n && n % 4 == 0);
    const uint8_t *cached;
    for (unsigned k = 0; k < 2; ++k) {
        CHECK(mp_jitcache_get(cache, 1, code, count * 4, &cached) == n);
        CHECK(cached && !memcmp(cached, output, n));
    }
    CHECK(mp_cpu_run(&expected.cpu, code, count * 4, input.cpu.pc, count) == MP_CPU_LIMIT);
    CHECK(expected.cpu.pc == input.cpu.pc + count * 4);
    CHECK(expected.cpu.nzcv == input.cpu.nzcv && expected.cpu.tpidr_el0 == input.cpu.tpidr_el0);
    expected.cpu.pc = input.cpu.pc; /* Dispatch advances PC, not the leaf. */
    if (edge) {
        struct bank oracle;
        memcpy(&oracle, &input, sizeof oracle);
        for (size_t i = 0; i < count; ++i) {
            const unsigned rd = edge[i].op & 31;
            if (rd == 31) oracle.cpu.sp = edge[i].answer;
            else oracle.cpu.x[rd] = edge[i].answer;
        }
        if (memcmp(&oracle, &expected, sizeof oracle)) {
            fprintf(stderr, "interpreter disagrees with case %u (starts with 0x%08" PRIx32 ")\n",
                    id, edge->op);
            exit(1);
        }
    }

    address(0, "bank", id);
    printf(" add x0,x0,#8\n bl Lblock%u\n bl LcheckABI\n", id);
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

/* Generate 18 blocks of 16 independent answers. Sources x6 and x4 stay
   fixed; x8..x23 retain all results until the linked harness compares them. */
static void sweep_lsl(mp_jitcache_t *cache, unsigned first_id) {
    for (unsigned op = 0; op < 3; ++op) {
        for (unsigned x = 0; x <= 1; ++x) {
            for (unsigned start = 0; start < (x ? 64u : 32u); start += 16) {
                struct edge group[16];
                for (unsigned i = 0; i < 16; ++i) {
                    const unsigned shift = start + i;
                    const uint64_t lhs = UINT64_C(0xcccccccccccccccc);
                    const uint64_t rhs = UINT64_C(0x0123456789abcdef) << shift;
                    const uint64_t answer = op == 0 ? lhs & rhs : op == 1 ? lhs | rhs : lhs ^ rhs;
                    group[i].op = 0x0a0400c0u | (x << 31) | (op << 29) | (shift << 10) | (8 + i);
                    group[i].answer = x ? answer : (uint32_t)answer;
                }
                generate_case(cache, first_id++, 16, group, 0);
            }
        }
    }
}

/* 160-byte frame: frame record, x19..x28, low halves of v8..v15. */
static void saved_pairs(const char *op) {
    for (unsigned r = 19; r < 29; r += 2)
        printf(" %s x%u,x%u,[sp,#%u]\n", op, r, r + 1, 16 + 8 * (r - 19));
    for (unsigned r = 8; r < 16; r += 2)
        printf(" %s d%u,d%u,[sp,#%u]\n", op, r, r + 1, 96 + 8 * (r - 8));
}

static void start_harness(void) {
    puts(".data\n.balign 8\nLframe0: .quad 0\nLsentinels0:");
    for (unsigned i = 1; i <= 18; ++i)
        printf(" .quad 0x%016" PRIx64 "\n", UINT64_C(0x85ebca6b9e3779b9) * i);
    puts(".text\n.balign 4\n#ifdef __APPLE__\n.globl _main\n_main:\n"
         "#else\n.global _start\n_start:\n#endif\n"
         " stp x29,x30,[sp,#-160]!\n mov x29,sp");
    saved_pairs("stp");
    address(11, "frame", 0);
    puts(" str x29,[x11]");
    address(11, "sentinels", 0);
    for (unsigned i = 0; i < 10; ++i) printf(" ldr x%u,[x11],#8\n", 19 + i);
    for (unsigned i = 0; i < 8; ++i) printf(" ldr d%u,[x11],#8\n", 8 + i);
}

static void finish_harness(void) {
    puts(" mov w0,#0\n b Ldone\nLfail:\n mov w0,w5\n b Ldone\nLcheckABI:");
    /* Check both SP and FP against independent storage. Do not dereference
       either until SP is restored, even on a failing leaf. MOV keeps NZCV. */
    address(11, "frame", 0);
    puts(" ldr x11,[x11]\n mov w0,#212\n cmp sp,x11\n mov sp,x11\n b.ne Ldone\n"
         " mov w0,#211\n cmp x29,x11\n b.ne Ldone");
    address(11, "sentinels", 0);
    for (unsigned i = 0; i < 10; ++i)
        printf(" mov w0,#%u\n ldr x9,[x11],#8\n cmp x%u,x9\n b.ne Ldone\n",
               201 + i, 19 + i);
    for (unsigned i = 0; i < 8; ++i)
        printf(" mov w0,#%u\n ldr x9,[x11],#8\n fmov x10,d%u\n cmp x10,x9\n b.ne Ldone\n",
               213 + i, 8 + i);
    puts(" ret\nLdone:");
    saved_pairs("ldp");
    puts(" ldp x29,x30,[sp],#160\n#ifdef __APPLE__\n ret\n#else\n mov x8,#93\n svc #0\n#endif");
}

int main(void) {
    const uint32_t endian = 1;
    CHECK(*(const uint8_t *)&endian == 1);
    reject_unsupported();
    mp_jitcache_t cache;
    mp_jitcache_init(&cache);
    start_harness();
    unsigned id = 0;
    for (unsigned i = 0; i < 128; ++i) generate_case(&cache, ++id, i % 64 + 1, NULL, 0);
    for (unsigned i = 0; i < sizeof edges / sizeof *edges; ++i)
        generate_case(&cache, ++id, 1, &edges[i], 0);
    /* Preserve the old seeded corpus. Also test full-length blocks over
       every initial NZCV value, one pure logical and 15 interleaved. */
    for (unsigned i = 0; i < 16; ++i)
        generate_case(&cache, ++id, 64, NULL, i ? 2 : 1);
    CHECK(id == 200); /* 201..220 are reserved for host ABI failures. */
    id = 220;
    for (unsigned i = 0; i < sizeof lsl_edges / sizeof *lsl_edges; ++i)
        generate_case(&cache, ++id, 1, &lsl_edges[i], 0);
    CHECK(id == 232);
    sweep_lsl(&cache, id + 1);
    finish_harness();
    CHECK(!ferror(stdout));
    return 0;
}
