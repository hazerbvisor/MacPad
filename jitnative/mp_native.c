#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "mp_native.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

static _Thread_local const char *reason = "native runner requires Apple Silicon macOS";
const char *mp_native_unavailable_reason(void) { return reason; }

#if defined(__APPLE__) && TARGET_OS_OSX && defined(__aarch64__) && !defined(__arm64e__)
#include "mp_jitcache.h"

#include <libkern/OSCacheControl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum { MAX_TEXT = 64 * 4, MAX_CODE = 4096, NATIVE_SLOTS = 8 };
typedef struct {
    size_t key_size;
    uint8_t key[MAX_TEXT];
} native_slot;
struct mp_native {
    void *mapping;
    native_slot slots[NATIVE_SLOTS];
    mp_jitcache_t cache;
    size_t next_slot;
    uint64_t runs;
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
    mp_jitcache_init(&n->cache);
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
    if (!n || !cpu || !text || !length || length > MAX_TEXT ||
        !pthread_equal(n->owner, pthread_self()))
        return 0;
    size_t slot = 0;
    while (slot < NATIVE_SLOTS &&
           (n->slots[slot].key_size != length || memcmp(n->slots[slot].key, text, length))) ++slot;
    if (slot == NATIVE_SLOTS) {
        slot = n->next_slot;
        const uint8_t *emitted = NULL;
        const size_t count = mp_jitcache_get(&n->cache, 0, text, length, &emitted);
        if (!count || count > MAX_CODE || !emitted) return 0;
        /* This scope is single-owner and contains only the fixed buffer copy.
           It does not execute guest code or call fixture callbacks while open. */
        uint8_t *const target = (uint8_t *)n->mapping + slot * MAX_CODE;
        pthread_jit_write_protect_np(0);
        memcpy(target, emitted, count);
        pthread_jit_write_protect_np(1);
        sys_icache_invalidate(target, count);
        memcpy(n->slots[slot].key, text, length);
        n->slots[slot].key_size = length;
        n->next_slot = (slot + 1) % NATIVE_SLOTS;
    }
    void (*entry)(mp_cpu *);
    _Static_assert(sizeof entry == sizeof n->mapping, "unexpected host function pointer layout");
    const void *target = (uint8_t *)n->mapping + slot * MAX_CODE;
    memcpy(&entry, &target, sizeof entry);
    entry(cpu);
    if (n->runs != UINT64_MAX) ++n->runs;
    return 1;
}

uint64_t mp_native_run_count(const mp_native *n) {
    return n ? n->runs : 0;
}
#else
mp_native *mp_native_create(void) { return NULL; }
void mp_native_destroy(mp_native *n) { (void)n; }
int mp_native_backend(void *n, mp_cpu *cpu, const uint8_t *text, size_t length) {
    (void)n; (void)cpu; (void)text; (void)length; return 0;
}
uint64_t mp_native_run_count(const mp_native *n) { (void)n; return 0; }
#endif
