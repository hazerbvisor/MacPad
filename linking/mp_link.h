#ifndef MACPAD_MP_LINK_H
#define MACPAD_MP_LINK_H

#include "../image/mp_image.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Only for fresh, disjoint self-authored fixture images from mp_image_open.
 * Resolve one direct private dependency and stage all fixups before committing
 * them. Both images must use either classic or supported chained metadata.
 * Success consumes both fresh mappings; use a new pair for another run.
 * No host loader, path lookup, or guest execution. Returns 1 on success.
 * Pass a separate error buffer of capacity bytes (or NULL, 0). */
int mp_link_pair(mp_image *app, mp_image *dylib, char *error, size_t capacity);

/* Find a regular export in a dyld trie. A leading underscore is
 * significant. On failure return 0 and leave the guest address unchanged. */
int mp_link_export(const mp_image *image, const char *symbol, uint64_t *address);

#ifdef __cplusplus
}
#endif
#endif
