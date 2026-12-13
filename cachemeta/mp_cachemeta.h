#ifndef MACPAD_MP_CACHEMETA_H
#define MACPAD_MP_CACHEMETA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixture-only caps, not dyld limits. See README.md for the supported profile. */
enum {
    MP_CACHEMETA_FILES = 8, MP_CACHEMETA_MAPS_PER_FILE = 16,
    MP_CACHEMETA_BYTES = 4 * 1024 * 1024, MP_CACHEMETA_REGION = 64 * 1024 * 1024
};
typedef enum { MP_CACHEMETA_ARM64 = 1, MP_CACHEMETA_ARM64E } mp_cachemeta_cpu;
typedef enum {
    MP_CACHEMETA_OK, MP_CACHEMETA_ARGUMENT, MP_CACHEMETA_LIMIT, MP_CACHEMETA_HEADER,
    MP_CACHEMETA_CPU, MP_CACHEMETA_FAMILY, MP_CACHEMETA_UUID,
    MP_CACHEMETA_SPLIT, MP_CACHEMETA_MAPPING
} mp_cachemeta_status;

typedef struct { const uint8_t *bytes; size_t size; } mp_cachemeta_file;
typedef struct {
    uint8_t uuid[16]; /* Expected main fixture identity, not authentication. */
    mp_cachemeta_cpu cpu;
    uint32_t type, subtype;
} mp_cachemeta_target;

typedef struct {
    uint64_t address, size, file_offset;
    size_t file_index;
} mp_cachemeta_mapping;

typedef struct {
    size_t file_count, mapping_count;
    uint8_t uuids[MP_CACHEMETA_FILES][16];
    mp_cachemeta_mapping mappings[MP_CACHEMETA_FILES * MP_CACHEMETA_MAPS_PER_FILE];
} mp_cachemeta_report;

/* Inspect immutable, self-authored byte arrays in main-then-subcache order.
 * Callers keep all inputs stable for the call; out must be separate. Each
 * reader owns its output. Success returns a pointer-free snapshot, failure
 * clears out. No file access, allocation, guest mapping or execution. */
mp_cachemeta_status mp_cachemeta_check(const mp_cachemeta_file *files, size_t count,
                                      const mp_cachemeta_target *target,
                                      mp_cachemeta_report *out);

/* For a successful unmodified report, resolve a nonempty unslid span in one
 * mapping. Return 1 and fill both outputs, or 0 and leave them unchanged. */
int mp_cachemeta_locate(const mp_cachemeta_report *report, uint64_t address,
                        uint64_t length, size_t *file_index, uint64_t *offset);

#ifdef __cplusplus
}
#endif
#endif
