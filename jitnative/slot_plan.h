#ifndef MACPAD_NATIVE_SLOT_PLAN_H
#define MACPAD_NATIVE_SLOT_PLAN_H

/* Private, plain-data portion of the native runner. The portable test can
   check selection and publication without creating an executable mapping. */
#include "mp_jitcache.h"

#include <string.h>

enum { NATIVE_SLOTS = 8, MAX_CODE = 4096 };
_Static_assert((size_t)MP_JITCACHE_MAX_OUTPUT <= MAX_CODE, "emitter outgrew a slot");

typedef struct {
    size_t key_size;
    uint8_t key[MP_JITCACHE_MAX_INPUT];
} native_slot;

typedef struct {
    native_slot slots[NATIVE_SLOTS];
    mp_jitcache_t cache;
    size_t next_slot;
    uint64_t runs, hits, misses, rejects;
} native_slots;

typedef struct {
    size_t index, bytes;
    const uint8_t *emitted;
} slot_plan;

static inline void increment(uint64_t *value) {
    if (*value != UINT64_MAX) ++*value;
}

/* A zero-byte plan is an exact match with an already published slot.
   Only misses consult the independent, non-executable emitter cache. */
static inline int plan_slot(native_slots *s, const uint8_t *text, size_t length,
                            slot_plan *plan) {
    *plan = (slot_plan){0};
    if (!text || !length || length % 4 || length > MP_JITCACHE_MAX_INPUT)
        return 0;
    for (size_t i = 0; i < NATIVE_SLOTS; ++i) {
        if (s->slots[i].key_size == length && !memcmp(s->slots[i].key, text, length)) {
            plan->index = i;
            return 1;
        }
    }
    plan->index = s->next_slot;
    plan->bytes = mp_jitcache_get(&s->cache, 0, text, length, &plan->emitted);
    return plan->emitted && plan->bytes && plan->bytes <= MAX_CODE && !(plan->bytes % 4);
}

/* Publish a cold slot only after its code and instruction cache are ready. */
static inline void publish_slot(native_slots *s, size_t index,
                                const uint8_t *text, size_t length) {
    memcpy(s->slots[index].key, text, length);
    s->slots[index].key_size = length;
    s->next_slot = (index + 1) % NATIVE_SLOTS;
}

#endif
