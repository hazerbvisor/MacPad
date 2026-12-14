#ifndef MACPAD_MP_CACHE_V5_H
#define MACPAD_MP_CACHE_V5_H

#include "mp_cachemeta.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Modern macOS arm64e metadata only. A successful report is not a guest
 * mapping, authenticated identity or admission to the executable route. */
enum {
    MP_CACHE_V5_FILES = 128, MP_CACHE_V5_MAPS_PER_FILE = 32,
    MP_CACHE_V5_ROWS = 1024, MP_CACHE_V5_PAGE = 16384
};
typedef enum {
    MP_CACHE_V5_OK, MP_CACHE_V5_ARGUMENT, MP_CACHE_V5_LIMIT, MP_CACHE_V5_READ,
    MP_CACHE_V5_HEADER, MP_CACHE_V5_MEMBER, MP_CACHE_V5_TABLE,
    MP_CACHE_V5_RANGE, MP_CACHE_V5_LABEL, MP_CACHE_V5_SLIDE
} mp_cache_v5_status;

/* Copy exactly n bytes (1..32) and return 1, or fail with any other result.
 * File indices follow the main file's child table order, never filenames.
 * Provide one immutable view for the full call. No callbacks are retained. */
typedef int (*mp_cache_v5_read)(void *context, size_t file, uint64_t at,
                                uint8_t *bytes, size_t n);
typedef struct {
    void *context;
    mp_cache_v5_read read;
    const uint64_t *sizes; /* main first, followed by its children */
    size_t count;
} mp_cache_v5_source;

typedef struct {
    mp_cachemeta_mapping span; /* unslid; init_prot is a numeric label */
    uint64_t flags, slide_offset, slide_size; /* member-relative metadata */
    uint32_t max_prot, page_count, pages_with_starts;
} mp_cache_v5_row;
typedef struct {
    uint64_t base, size, max_slide;
    size_t file_count, row_count;
    uint8_t uuids[MP_CACHE_V5_FILES][16];
    mp_cache_v5_row rows[MP_CACHE_V5_ROWS]; /* ascending VM order */
} mp_cache_v5_report;

/* Caller owns out (prefer non-stack storage), separate from all inputs.
 * On failure the complete report is cleared. No calls to guest code,
 * pointer traversal, or code-signature verification. */
mp_cache_v5_status mp_cache_v5_inspect(const mp_cache_v5_source *source,
                                       const mp_cachemeta_target *target,
                                       mp_cache_v5_report *out);

/* Resolve a nonempty span in one row of an unmodified successful report.
 * Slide only the VM address. Returns 1 on success; on failure both output
 * values remain unchanged. */
int mp_cache_v5_locate(const mp_cache_v5_report *report, uint64_t slide,
                       uint64_t address, uint64_t length,
                       size_t *file_index, uint64_t *file_offset);

#ifdef __cplusplus
}
#endif
#endif
