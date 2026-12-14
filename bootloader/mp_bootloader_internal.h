#ifndef MACPAD_BOOTLOADER_INTERNAL_H
#define MACPAD_BOOTLOADER_INTERNAL_H

#include "mp_bootloader.h"

/* Additional internal predicate for an immutable local snapshot only.
 * Receives the provisional profile before any slot reads. A predicate may
 * narrow the accepted set, never replace the parser or grant execution.
 * Do not retain or modify the borrowed inputs. Discard any derived values
 * unless the entire census succeeds. Not an API for the Files inspector. */
typedef int (*mp_bl_profile_filter)(const mp_bl_slice *slice, const uint8_t *file,
                                    void *context);
int mp_bl_count_arm64e_if(const uint8_t *file, size_t length, mp_bl_chain_counts *out,
                          mp_bl_profile_filter filter, void *context);

#endif
