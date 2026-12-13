#ifndef MACPAD_MP_BOOTLOADER_H
#define MACPAD_MP_BOOTLOADER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_BL_MAX_SLICES = 8, MP_BL_MAX_SEGMENTS = 16, MP_BL_READ_LIMIT = 65536,
    MP_BL_FAT = 1, MP_BL_ARM64E = 2, MP_BL_SUBTYPE = 4, MP_BL_LAYOUT = 8,
    MP_BL_COMMANDS = 16, MP_BL_CHAINS = 32, MP_BL_IDENTITY = 64,
    MP_BL_PLATFORM = 128, MP_BL_ENTRY = 256, MP_BL_ROLE = 512,
    MP_BL_FLAGS = 1024, MP_BL_UNPINNED = 2048
};

typedef struct {
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t maxprot, initprot, flags, sections;
    uint16_t pointer_format, page_size, page_count;
} mp_bl_segment;

typedef struct {
    uint64_t slice_offset, slice_size, header_size;
    uint64_t base, pc, entry_offset; /* unslid base, raw PC, file offset within slice */
    uint32_t raw_subtype, filetype, flags, platform, minos, sdk, blockers;
    uint32_t segment_count, extra_commands, imports, fixups_offset, fixups_size;
    uint8_t uuid[16];
    int has_uuid, has_entry, entry_in_text, has_fixups;
    mp_bl_segment segments[MP_BL_MAX_SEGMENTS];
} mp_bl_slice;

typedef struct {
    uint32_t count, bytes_read;
    mp_bl_slice slices[MP_BL_MAX_SLICES];
} mp_bl_report;

/* Read exactly length bytes into dst; return 1 on success, 0 on failure.
 * The same immutable regular file must back the whole call. The reader and
 * report must not alias. On malformed/unsupported metadata or read failure,
 * return 0 and clear out. A report (1) NEVER implies execution permission. */
typedef int (*mp_bl_read)(void *user, uint64_t offset, void *dst, size_t length);
int mp_bootloader_profile(mp_bl_read read_bytes, void *user, uint64_t size,
                          mp_bl_report *out);
/* Borrow an already opened regular fd. Does not close, seek or change flags. */
int mp_bootloader_fd(int fd, mp_bl_report *out);
/* Explicit unprivileged regular file only. Refuses final symlinks. */
int mp_bootloader_path(const char *path, mp_bl_report *out);
/* Pointer valid only for the lifetime of an unchanged successful report. */
const mp_bl_slice *mp_bootloader_slice(const mp_bl_report *report, unsigned index);
const mp_bl_segment *mp_bootloader_segment(const mp_bl_slice *slice, unsigned index);

#ifdef __cplusplus
}
#endif
#endif
