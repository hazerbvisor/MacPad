#ifndef MACPAD_MP_CACHELOOKUP_H
#define MACPAD_MP_CACHELOOKUP_H

#include "../cachemeta/mp_cachemeta.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_CACHELOOKUP_IMAGES = 32, MP_CACHELOOKUP_NAME = 255 };

typedef enum {
    MP_CACHELOOKUP_OK, MP_CACHELOOKUP_ARGUMENT, MP_CACHELOOKUP_CACHE,
    MP_CACHELOOKUP_TABLE, MP_CACHELOOKUP_PATH, MP_CACHELOOKUP_IMAGE,
    MP_CACHELOOKUP_OVERLAP, MP_CACHELOOKUP_NOT_FOUND, MP_CACHELOOKUP_TRIE
} mp_cachelookup_status;

typedef struct {
    size_t image_index, file_index;
    uint64_t header_address; /* Unslid guest VA, not a pointer. */
    uint64_t header_offset;  /* File offset within file_index. */
    uint8_t uuid[16];        /* Embedded image, not containing member. */
} mp_cachelookup_result;

/* Validate our inert split-cache fixture, then look up one exact absolute
 * install name. Any advertised path trie must agree with all index rows.
 * name_size counts readable bytes, excluding any final NUL.
 * Keep all input stable and separate from out for the call. Any failure
 * clears out. No I/O, host path resolution, byte ownership or execution. */
mp_cachelookup_status mp_cachelookup_find(const mp_cachemeta_file *files, size_t count,
                                         const mp_cachemeta_target *target,
                                         const char *name, size_t name_size,
                                         mp_cachelookup_result *out);

#ifdef __cplusplus
}
#endif
#endif
