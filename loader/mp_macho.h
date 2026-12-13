#ifndef MACPAD_MP_MACHO_H
#define MACPAD_MP_MACHO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The Phase 0 format is deliberately narrow: __TEXT + __DATA. */
#define MP_MACHO_MAX_SEGMENTS 2u
#define MP_MACHO_PAGE_SIZE 16384u

typedef enum {
    MP_MACHO_OK = 0,
    MP_MACHO_INVALID,
    MP_MACHO_TRUNCATED,
    MP_MACHO_UNSUPPORTED,
    MP_MACHO_BAD_RANGE,
    MP_MACHO_BAD_ENTRY
} mp_macho_status;

typedef struct {
    char name[17];
    uint64_t vmaddr, vmsize;
    uint64_t fileoff, filesize;
    uint32_t initprot, maxprot; /* Guest Mach flags: read 1, write 2, execute 4. */
    uint64_t section_addr, section_size, section_offset;
} mp_macho_segment;

typedef struct {
    uint64_t entry;          /* Guest virtual address, not a host pointer. */
    uint64_t entry_offset;   /* File offset of the initial instruction. */
    uint32_t min_macos, sdk; /* Packed major.minor.patch from LC_BUILD_VERSION. */
    size_t segment_count;
    mp_macho_segment segments[MP_MACHO_MAX_SEGMENTS];
} mp_macho_image;

/* Metadata only. Input and output may not overlap. On failure *out is zero.
 * No pointers into bytes are retained, no code is mapped or executed. */
mp_macho_status mp_macho_parse(const uint8_t *bytes, size_t length,
                               mp_macho_image *out);
const char *mp_macho_strerror(mp_macho_status status);

#ifdef __cplusplus
}
#endif
#endif
