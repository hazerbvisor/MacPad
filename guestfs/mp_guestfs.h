#ifndef MACPAD_MP_GUESTFS_H
#define MACPAD_MP_GUESTFS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A private fixture namespace, not a Darwin filesystem or descriptor ABI. */
enum {
    MP_GUESTFS_MAX_FILES = 16,
    MP_GUESTFS_MAX_HANDLES = 16,
    MP_GUESTFS_MAX_PATH = 255, /* Bytes excluding any terminator. */
    MP_GUESTFS_MAX_READ = 4096,
    MP_GUESTFS_MAX_FILE = 4 * 1024 * 1024
};

typedef enum {
    MP_GUESTFS_OK = 0,
    MP_GUESTFS_INVALID,
    MP_GUESTFS_NOT_FOUND,
    MP_GUESTFS_BAD_HANDLE,
    MP_GUESTFS_RANGE,
    MP_GUESTFS_LIMIT,
    MP_GUESTFS_FULL
} mp_guestfs_status_t;

typedef struct {
    uint32_t owner;
    const char *path;
    const void *bytes;
    size_t length;
} mp_guestfs_file_t;

/* Host-owned, exposed for static allocation. Never copy this into a guest. */
typedef struct {
    mp_guestfs_file_t files[MP_GUESTFS_MAX_FILES];
    size_t names[MP_GUESTFS_MAX_FILES], count;
    struct { uint32_t id; size_t file; } handles[MP_GUESTFS_MAX_HANDLES];
    uint32_t last_id;
} mp_guestfs_t;

/* Initialize once per session. On success descriptors are copied, not their
 * immutable NUL-terminated paths or data. These are trusted host buffers and
 * must remain alive until task exit or session teardown. Calls are serialized
 * and use the scheduler's nonzero owner ID, never one supplied by guest code.
 * Errors leave all outputs and state unchanged. Do not alias buffers. */
mp_guestfs_status_t mp_guestfs_init(mp_guestfs_t *fs,
                                   const mp_guestfs_file_t *files, size_t count);

/* Explicit path byte span; never include a trailing NUL. Both outputs required. */
mp_guestfs_status_t mp_guestfs_open(mp_guestfs_t *fs, uint32_t owner,
                                   const void *path, size_t path_length,
                                   uint32_t *handle, size_t *length);

/* Read at most capacity bytes into host scratch. EOF succeeds with zero bytes;
 * an offset past EOF is an error. Nonzero capacity requires a writable buffer. */
mp_guestfs_status_t mp_guestfs_pread(const mp_guestfs_t *fs, uint32_t owner,
                                    uint32_t handle, uint64_t offset,
                                    void *dst, size_t capacity, size_t *count);
mp_guestfs_status_t mp_guestfs_close(mp_guestfs_t *fs, uint32_t owner, uint32_t handle);
mp_guestfs_status_t mp_guestfs_task_exit(mp_guestfs_t *fs, uint32_t owner);

#ifdef __cplusplus
}
#endif
#endif
