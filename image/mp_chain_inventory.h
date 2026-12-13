#ifndef MACPAD_MP_CHAIN_INVENTORY_H
#define MACPAD_MP_CHAIN_INVENTORY_H

#include "mp_image.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_CHAIN_SLOTS = 128 };

typedef struct {
    uint64_t slot_offset, target_offset; /* Both relative to image->base. */
} mp_chain_slot;

typedef struct {
    size_t count;
    uint32_t page_size, pointer_format;
    mp_chain_slot slots[MP_CHAIN_SLOTS];
} mp_chain_inventory;

/* Inventory the immutable file of an open MacPad bootstrap fixture. Does not
 * read or change its mutable guest bytes. Only untagged, image-local rebases
 * in our bounded, import-free LLD profile are supported. A complete inventory
 * returns 1. On failure return 0 and clear out; no prefixes are published.
 * Keep out separate from the image and its backing bytes. Neither uuid nor
 * this metadata result constitutes authorization to launch an image. */
int mp_chain_inventory_read(const mp_image *image, mp_chain_inventory *out);

#ifdef __cplusplus
}
#endif
#endif
