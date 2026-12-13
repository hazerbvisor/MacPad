#include "mp_replay_table.h"

#include <string.h>

int mp_replay_backend(void *context, mp_cpu *state, const uint8_t *text, size_t size)
{
    mp_replay_stats *stats = context;
    if (!stats) return 0;
    if (state && text && size && size <= MP_REPLAY_BYTES && !(size & 3) &&
        mp_replay_count <= MP_REPLAY_UNIQUE) {
        for (size_t i = 0; i < mp_replay_count; ++i) {
            const mp_replay_entry *entry = &mp_replay_table[i];
            if (entry->size == size && memcmp(text, entry->key, size) == 0) {
                entry->leaf(state);
                if (stats->accepted != SIZE_MAX) ++stats->accepted;
                return 1;
            }
        }
    }
    if (stats->declined != SIZE_MAX) ++stats->declined;
    return 0;
}
