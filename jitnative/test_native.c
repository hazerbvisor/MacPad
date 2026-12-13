#include "mp_native.h"
#include "slot_plan.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "native check failed at line %d: %s\n", __LINE__, #expr); \
    return 0; \
} } while (0)

static void word(uint8_t *out, uint32_t code) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(code >> (8u * i));
}

static int fetch(void *ctx, uint64_t address, uint8_t *dst, size_t size) {
    if (address < 0x1000 || address >= 0x1010 || size > 0x1010 - address) return 0;
    memcpy(dst, (const uint8_t *)ctx + (size_t)(address - 0x1000), size);
    return 1;
}

static int same(const mp_cpu *a, const mp_cpu *b) {
    return !memcmp(a->x, b->x, sizeof a->x) && a->sp == b->sp && a->pc == b->pc &&
           a->nzcv == b->nzcv && a->tpidr_el0 == b->tpidr_el0;
}

/* 43 cold groups of up to three. Thirteen distinct keys exceed eight slots. */
static void program(uint8_t code[16], unsigned x) {
    word(code, 0x91000000u | ((11u + x / 3u % 13u) << 10)); /* ADD X0,X0,#imm */
    word(code + 4, 0xd10043ffu); /* SUB SP,SP,#16 */
    word(code + 8, 0xb9000000u); /* STR W0,[X0]: no write callback */
    word(code + 12, 0xd65f03c0u);
}

/* Exercise the exact production slot planner as data. No executable mapping
   or native runner is created, even on Apple Silicon. */
static int portable(void) {
    native_slots slots = {0};
    mp_jitcache_init(&slots.cache);
    uint8_t code[16];
    slot_plan plan;
    unsigned cold = 0, hot = 0;
    for (unsigned i = 0; i < 128; ++i) {
        program(code, i);
        CHECK(plan_slot(&slots, code, 8, &plan));
        CHECK(plan.index == (i / 3) % NATIVE_SLOTS);
        if (!(i % 3)) {
            CHECK(plan.bytes && plan.emitted && plan.bytes == mp_cpu_emit_arm64(code, 8, NULL, 0));
            publish_slot(&slots, plan.index, code, 8);
            ++cold;
        } else {
            CHECK(!plan.bytes && !plan.emitted);
            ++hot;
        }
        /* A valid prefix and matching first word do not authorize a longer key. */
        CHECK(!plan_slot(&slots, code, 12, &plan));
    }
    CHECK(cold == 43 && hot == 85);
    CHECK(!plan_slot(&slots, NULL, 8, &plan));
    CHECK(!plan_slot(&slots, code, 0, &plan));
    CHECK(!plan_slot(&slots, code, 6, &plan));
    CHECK(!plan_slot(&slots, code, SIZE_MAX - 3, &plan));
    CHECK(plan_slot(&slots, code, 8, &plan) && !plan.bytes);
    CHECK(plan_slot(&slots, code, 4, &plan) && plan.bytes);
    uint64_t counter = UINT64_MAX - 1;
    increment(&counter);
    increment(&counter);
    CHECK(counter == UINT64_MAX);
    CHECK(!mp_native_run_count(NULL) && !mp_native_hit_count(NULL) &&
          !mp_native_miss_count(NULL) && !mp_native_reject_count(NULL));
    mp_cpu initial = {.x = {42}, .sp = 8192, .pc = 0x1000, .nzcv = 0x60000000u, .tpidr_el0 = 11};
    mp_cpu ref = initial, fallback = initial;
    CHECK(!mp_native_backend(NULL, &fallback, code, 8) && same(&initial, &fallback));
    CHECK(mp_cpu_run_mapped(&ref, 4, fetch, NULL, NULL, code) == MP_CPU_FAULT);
    CHECK(mp_cpu_run_mapped_with_backend(&fallback, 4, fetch, NULL, NULL, code,
                                         mp_native_backend, NULL) == MP_CPU_FAULT);
    CHECK(same(&ref, &fallback) && ref.pc == 0x1008 && ref.sp == 8176);
    return 1;
}

typedef struct {
    mp_native *native;
    unsigned compared;
} live_check;

static int checked_leaf(void *ctx, mp_cpu *cpu, const uint8_t *text, size_t length) {
    live_check *check = ctx;
    mp_cpu ref = *cpu, result = *cpu;
    CHECK(length == 8);
    CHECK(mp_cpu_run(&ref, text, length, cpu->pc, length / 4) == MP_CPU_LIMIT);
    CHECK(ref.pc == cpu->pc + length);
    ref.pc = cpu->pc; /* The dispatcher, not the leaf, advances PC. */
    CHECK(mp_native_backend(check->native, &result, text, length) == 1);
    /* Check before the caller discards non-arithmetic fields. */
    CHECK(same(&ref, &result));
    ++check->compared;
    *cpu = result;
    return 1;
}

static int live(mp_native *native) {
    live_check check = {.native = native};
    CHECK(mp_native_unavailable_reason()[0] == '\0');
    for (unsigned x = 0; x < 128; ++x) {
        uint8_t code[16];
        program(code, x);
        mp_cpu interp = {.x = {UINT64_MAX - x}, .sp = 4096, .pc = 0x1000,
                         .nzcv = 0xa0000000u, .tpidr_el0 = 0x9900};
        mp_cpu accel = interp;
        CHECK(mp_cpu_run_mapped(&interp, 4, fetch, NULL, NULL, code) == MP_CPU_FAULT);
        CHECK(mp_cpu_run_mapped_with_backend(&accel, 4, fetch, NULL, NULL, code,
                                             checked_leaf, &check) == MP_CPU_FAULT);
        CHECK(same(&accel, &interp) && accel.pc == 0x1008);
        CHECK(check.compared == x + 1 && mp_native_run_count(native) == x + 1);
        CHECK(mp_native_miss_count(native) == x / 3 + 1);
        CHECK(mp_native_hit_count(native) == x - x / 3);
        CHECK(!mp_native_backend(native, &accel, code + 8, 4) && same(&accel, &interp));
        CHECK(mp_native_reject_count(native) == x + 1);
    }
    const uint32_t rejected[] = {0xd4001001u, 0xf9400001u, 0xf9000001u, 0xd65f03c0u};
    for (size_t i = 0; i < sizeof rejected / sizeof *rejected; ++i) {
        uint8_t pair[8];
        word(pair, 0x91002c00u);
        word(pair + 4, rejected[i]);
        const mp_cpu initial = {.x = {42}, .sp = 8192, .pc = 0x1000};
        mp_cpu untouched = initial;
        CHECK(!mp_native_backend(native, &untouched, pair, sizeof pair));
        CHECK(same(&untouched, &initial));
    }
    CHECK(mp_native_run_count(native) == 128 && mp_native_hit_count(native) == 85 &&
          mp_native_miss_count(native) == 43 && mp_native_reject_count(native) == 132);
    printf("PASS: live native ARM64 runs=%" PRIu64 " hits=%" PRIu64 " misses=%" PRIu64
           " rejects=%" PRIu64 " interpreter_matches=%u\n", mp_native_run_count(native),
           mp_native_hit_count(native), mp_native_miss_count(native),
           mp_native_reject_count(native), check.compared);
    return 1;
}

int main(int argc, char **argv) {
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--portable") && strcmp(argv[1], "--require"))) {
        fputs("usage: test-native [--portable | --require]\n", stderr);
        return 2;
    }
    if (!portable()) return 1;
    if (argc == 1 || !strcmp(argv[1], "--portable")) {
        puts("PASS: portable slot planning and interpreter fallback; live JIT not requested");
        return 0;
    }
    mp_native *native = mp_native_create();
    if (!native) {
        fprintf(stderr, "native JIT unavailable (%s); no native run\n", mp_native_unavailable_reason());
        return 1;
    }
    int ok = live(native);
    mp_native_destroy(native);
    return ok ? 0 : 1;
}
