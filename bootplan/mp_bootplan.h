#ifndef MACPAD_MP_BOOTPLAN_H
#define MACPAD_MP_BOOTPLAN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_BOOTPLAN_SEGMENTS = 16, MP_BOOTPLAN_BYTES = 64 * 1024 * 1024,
    MP_BOOTPLAN_R = 1, MP_BOOTPLAN_W = 2, MP_BOOTPLAN_X = 4,
    MP_BOOTPLAN_SG_READ_ONLY = 0x10
};
typedef enum {
    MP_BOOTPLAN_TEXT = 1, MP_BOOTPLAN_DATA, MP_BOOTPLAN_LINKEDIT
} mp_bootplan_role;

typedef enum {
    MP_BOOTPLAN_OK, MP_BOOTPLAN_ARGUMENT, MP_BOOTPLAN_IDENTITY, MP_BOOTPLAN_CACHE,
    MP_BOOTPLAN_LIMIT, MP_BOOTPLAN_SLIDE, MP_BOOTPLAN_LAYOUT, MP_BOOTPLAN_FILE,
    MP_BOOTPLAN_ACCESS, MP_BOOTPLAN_OVERLAP, MP_BOOTPLAN_ENTRY, MP_BOOTPLAN_FIXUPS
} mp_bootplan_status;

/* Independent trusted expectations. cache_start is the already selected
 * guest reservation, not an address to which the loader slide is added. */
typedef struct {
    uint8_t uuid[16], sha256[32], cache_uuid[16];
    uint64_t file_size, preferred_base, max_slide, cache_start, cache_size;
    uint32_t page_size;
} mp_bootplan_pin;

typedef struct {
    mp_bootplan_role role;
    uint32_t initprot, maxprot, flags;
    uint64_t vmaddr, vmsize, fileoff, filesize;
} mp_bootplan_segment;

/* Normalized, unslid, standalone MH_DYLINKER facts from one immutable slice.
 * A trusted upstream reader must compute the digest, extract these fields,
 * and reject unknown profiles. No binary or filesystem access here. */
typedef struct {
    uint8_t uuid[16], sha256[32];
    uint32_t cputype, cpusubtype, platform, filetype, header_flags, from_cache;
    uint64_t file_size, header_size, entry, text_addr, text_offset, text_size;
    uint64_t fixups_offset, fixups_size;
    size_t count;
    mp_bootplan_segment segments[MP_BOOTPLAN_SEGMENTS];
} mp_bootplan_image;

/* Pointer-free copy, with slid guest VAs and unchanged file offsets. Only
 * the owner may update it, via mp_bootplan_lock. Never a host mapping. */
typedef struct {
    uint8_t uuid[16], sha256[32];
    uint64_t slide, entry, text_addr, text_size, fixups_addr, fixups_size;
    size_t count;
    mp_bootplan_segment segments[MP_BOOTPLAN_SEGMENTS];
} mp_bootplan;

/* Separate out from both inputs. Failure clears out. The functions below
 * require the successful, unmodified result and serialized access. */
mp_bootplan_status mp_bootplan_check(const mp_bootplan_pin *pin,
                                     const mp_bootplan_image *image,
                                     uint64_t slide, mp_bootplan *out);
/* A single aligned instruction in declared file-backed code, even while
 * some separate data ranges remain mutable. Does not retrieve any bytes. */
int mp_bootplan_can_fetch(const mp_bootplan *plan, uint64_t address);
int mp_bootplan_can_store(const mp_bootplan *plan, uint64_t address, uint64_t length);
/* One aligned, initially file-backed 8-byte data slot. This is a provenance
 * check, not proof the slot appears in an actual fixup chain. */
int mp_bootplan_slot(const mp_bootplan *plan, uint64_t address, uint64_t *file_offset);
/* Exact SG_READ_ONLY range only, RW -> R, idempotent and irreversible. */
int mp_bootplan_lock(mp_bootplan *plan, uint64_t address, uint64_t length);

#ifdef __cplusplus
}
#endif
#endif
