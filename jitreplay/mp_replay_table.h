#ifndef MACPAD_MP_REPLAY_TABLE_H
#define MACPAD_MP_REPLAY_TABLE_H

#include "mp_replay.h"

/* The linked loader + port-set app captures a larger bounded trace. Both
 * the offline generator and its replay binary must select the same limits. */
#ifdef MP_REPLAY_BOOTCACHE
enum { MP_REPLAY_BYTES = 64 * 4, MP_REPLAY_UNIQUE = 256, MP_REPLAY_LINES = 2048 };
#else
enum { MP_REPLAY_BYTES = 64 * 4, MP_REPLAY_UNIQUE = 128, MP_REPLAY_LINES = 1024 };
#endif

typedef struct {
    const uint8_t *key;
    size_t size;
    void (*leaf)(mp_cpu *);
} mp_replay_entry;

/* Generated C definitions. Never resolved from guest addresses. */
extern const mp_replay_entry mp_replay_table[];
extern const size_t mp_replay_count;

#endif
