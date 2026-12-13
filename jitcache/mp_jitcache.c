#include "mp_jitcache.h"
#include "../cpu/mp_cpu.h"

#include <string.h>

static void count(uint64_t *counter) {
    if (*counter != UINT64_MAX) ++*counter;
}

void mp_jitcache_init(mp_jitcache_t *cache) {
    if (!cache) return;
    memset(cache, 0, sizeof *cache);
    cache->epoch = 1;
}

void mp_jitcache_invalidate(mp_jitcache_t *cache) {
    if (!cache) return;
    /* Discard both keys and output, so epoch wrap cannot revive old data. */
    memset(cache->slots, 0, sizeof cache->slots);
    cache->epoch = cache->epoch == UINT64_MAX ? 1 : cache->epoch + 1;
    count(&cache->invalidations);
}

/* The hash selects a slot, never establishes a hit. */
static size_t index_for(uint32_t mode, const uint8_t *text, size_t n) {
    uint32_t h = UINT32_C(2166136261) ^ mode;
    for (size_t i = 0; i < n; ++i) h = (h ^ text[i]) * UINT32_C(16777619);
    return h % MP_JITCACHE_ENTRIES;
}

size_t mp_jitcache_get(mp_jitcache_t *cache, uint32_t mode, const uint8_t *text,
                       size_t size, const uint8_t **out) {
    if (out) *out = NULL;
    if (!cache) return 0;
    if (!out || !text || !size || (size & 3u) || size > MP_JITCACHE_MAX_INPUT) {
        count(&cache->rejected);
        return 0;
    }
    mp_jitcache_slot_t *slot = &cache->slots[index_for(mode, text, size)];
    if (slot->epoch == cache->epoch && slot->mode == mode && slot->size == size &&
        !memcmp(slot->key, text, size)) {
        count(&cache->hits);
        *out = slot->bytes;
        return slot->emitted;
    }

    /* Validation and emission happen together. The emitter guarantees no
     * output mutation on rejection, preserving even a colliding entry. */
    const size_t n = mp_cpu_emit_arm64(text, size, slot->bytes, sizeof slot->bytes);
    if (!n) {
        count(&cache->rejected);
        return 0;
    }
    count(&cache->misses);
    if (slot->emitted) count(&cache->evictions);
    slot->mode = mode;
    slot->size = size;
    slot->epoch = cache->epoch;
    slot->emitted = n;
    memcpy(slot->key, text, size);
    *out = slot->bytes;
    return n;
}
