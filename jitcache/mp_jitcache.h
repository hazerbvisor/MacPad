#ifndef MACPAD_MP_JITCACHE_H
#define MACPAD_MP_JITCACHE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_JITCACHE_ENTRIES = 8,
    MP_JITCACHE_MAX_INPUT = 64 * 4,
    /* Emitter: at most four host words per guest word, plus BTI and RET. */
    MP_JITCACHE_MAX_OUTPUT = 4 * (64 * 4 + 2)
};

typedef struct {
    uint64_t epoch;
    uint32_t mode;
    size_t size, emitted;
    uint8_t key[MP_JITCACHE_MAX_INPUT];
    uint8_t bytes[MP_JITCACHE_MAX_OUTPUT];
} mp_jitcache_slot_t;

/* Host-owned plain data, never executable. Use one initialized cache per
 * address space. Serialize access and treat slots as private. */
typedef struct {
    uint64_t hits, misses, evictions, invalidations, rejected, epoch;
    mp_jitcache_slot_t slots[MP_JITCACHE_ENTRIES];
} mp_jitcache_t;

void mp_jitcache_init(mp_jitcache_t *cache);
/* Call on image replacement or remapping, even at the same guest PC. */
void mp_jitcache_invalidate(mp_jitcache_t *cache);

/* Opaque CPU mode tag, exact little-endian guest bytes and current image
 * epoch form the key. The caller must first perform checked guest fetches.
 * No aliasing between cache, input and output argument. Returns byte count
 * and a borrowed pointer valid until the next cache operation; on rejection
 * returns 0 and clears *out. Never call or execute the returned data. */
size_t mp_jitcache_get(mp_jitcache_t *cache, uint32_t mode, const uint8_t *text,
                       size_t size, const uint8_t **out);

#ifdef __cplusplus
}
#endif
#endif
