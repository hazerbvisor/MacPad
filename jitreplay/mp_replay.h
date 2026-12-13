#ifndef MACPAD_MP_REPLAY_H
#define MACPAD_MP_REPLAY_H

#include "../cpu/mp_cpu.h"

/* Fixture-only mp_cpu_backend. The linked table and leaves must come from
 * the same generator invocation. Use one zeroed counter pair per run. */
typedef struct {
    size_t accepted, declined;
} mp_replay_stats;

/* Context is a non-null mp_replay_stats*. On a miss the scratch state is
 * untouched and the caller can interpret the block normally. */
int mp_replay_backend(void *context, mp_cpu *state, const uint8_t *text, size_t size);

#endif
