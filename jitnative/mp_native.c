#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "mp_native.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

static _Thread_local const char *reason = "native runner not requested";
const char *mp_native_unavailable_reason(void) { return reason; }

#if defined(__APPLE__) && TARGET_OS_OSX && !TARGET_OS_SIMULATOR && !TARGET_OS_MACCATALYST && defined(__aarch64__) && !defined(__arm64e__)
#include "slot_plan.h"

#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

struct mp_native {
    void *mapping;
    native_slots table;
    pthread_t owner;
};

mp_native *mp_native_create(void) {
    if (!pthread_jit_write_protect_supported_np()) {
        reason = "thread JIT write protection is unavailable on this host";
        return NULL;
    }
    mp_native *n = calloc(1, sizeof *n);
    if (!n) { reason = "could not allocate native runner state"; return NULL; }
    n->mapping = mmap(NULL, NATIVE_SLOTS * MAX_CODE, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (n->mapping == MAP_FAILED) {
        reason = "MAP_JIT allocation was denied or unavailable";
        free(n);
        return NULL;
    }
    mp_jitcache_init(&n->table.cache);
    reason = "";
    n->owner = pthread_self();
    return n;
}

void mp_native_destroy(mp_native *n) {
    if (!n) return;
    munmap(n->mapping, NATIVE_SLOTS * MAX_CODE);
    free(n);
}

int mp_native_backend(void *opaque, mp_cpu *cpu, const uint8_t *text, size_t length) {
    mp_native *n = opaque;
    if (!n || !pthread_equal(n->owner, pthread_self())) return 0;
    slot_plan plan;
    if (!cpu || !plan_slot(&n->table, text, length, &plan)) {
        increment(&n->table.rejects);
        return 0;
    }
    uint8_t *const target = (uint8_t *)n->mapping + plan.index * MAX_CODE;
    if (plan.bytes) {
        /* This scope is single-owner and contains only the fixed buffer copy.
           It does not execute guest code or call fixture callbacks while open. */
        pthread_jit_write_protect_np(0);
        memcpy(target, plan.emitted, plan.bytes);
        pthread_jit_write_protect_np(1);
        sys_icache_invalidate(target, plan.bytes);
        publish_slot(&n->table, plan.index, text, length);
    }
    void (*entry)(mp_cpu *);
    _Static_assert(sizeof entry == sizeof target, "unexpected host function pointer layout");
    memcpy(&entry, &target, sizeof entry);
    entry(cpu);
    increment(&n->table.runs);
    increment(plan.bytes ? &n->table.misses : &n->table.hits);
    return 1;
}

static int owned(const mp_native *n) {
    return n && pthread_equal(n->owner, pthread_self());
}
uint64_t mp_native_run_count(const mp_native *n) { return owned(n) ? n->table.runs : 0; }
uint64_t mp_native_hit_count(const mp_native *n) { return owned(n) ? n->table.hits : 0; }
uint64_t mp_native_miss_count(const mp_native *n) { return owned(n) ? n->table.misses : 0; }
uint64_t mp_native_reject_count(const mp_native *n) { return owned(n) ? n->table.rejects : 0; }
#else
mp_native *mp_native_create(void) {
    reason = "native runner requires an arm64 Apple Silicon macOS process";
    return NULL;
}
void mp_native_destroy(mp_native *n) { (void)n; }
int mp_native_backend(void *n, mp_cpu *cpu, const uint8_t *text, size_t length) {
    (void)n; (void)cpu; (void)text; (void)length; return 0;
}
uint64_t mp_native_run_count(const mp_native *n) { (void)n; return 0; }
uint64_t mp_native_hit_count(const mp_native *n) { (void)n; return 0; }
uint64_t mp_native_miss_count(const mp_native *n) { (void)n; return 0; }
uint64_t mp_native_reject_count(const mp_native *n) { (void)n; return 0; }
#endif
