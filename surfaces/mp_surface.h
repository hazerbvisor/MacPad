#ifndef MACPAD_SURFACE_H
#define MACPAD_SURFACE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Single-owner queue. Serialize access, including completion and shutdown. */
typedef struct mp_surface mp_surface;
enum { MP_SURFACE_SLOTS = 3, MP_SURFACE_RGBA8 = 1 };

typedef enum {
    MP_SURFACE_OK = 0, MP_SURFACE_INVALID, MP_SURFACE_STALE, MP_SURFACE_BUSY,
    MP_SURFACE_EMPTY, MP_SURFACE_UNMAPPED, MP_SURFACE_NO_MEMORY
} mp_surface_status;

/* Packed, top-left-first RGBA8 unorm, four bytes per pixel. Borrowed until
   release; resizing does not free an acquired frame. */
typedef struct {
    uint64_t generation, id;
    size_t width, height, bytes_per_row;
    const uint8_t *pixels;
} mp_surface_frame;

/* Read one complete guest row into temporary host storage, returning exactly
   1 on success. Do not retain the destination. Guest memory must be stable
   across all reads for one submission. */
typedef int (*mp_surface_read)(void *, uint64_t, uint8_t *, size_t);

mp_surface *mp_surface_create(size_t width, size_t height);
uint64_t mp_surface_generation(const mp_surface *s);
/* Also use resize with unchanged dimensions to invalidate pending frames. */
mp_surface_status mp_surface_resize(mp_surface *s, size_t width, size_t height);
/* Submit in increasing nonzero ID order per generation. Failed submissions
   do not consume the ID. A full queue signals BUSY rather than recycling. */
mp_surface_status mp_surface_submit(mp_surface *s, uint64_t generation,
                                    uint64_t id, unsigned format,
                                    uint64_t address, size_t stride,
                                    mp_surface_read read, void *context);
/* Acquiring the latest pending frame drops older pending frames. */
mp_surface_status mp_surface_acquire(mp_surface *s, mp_surface_frame *out);
/* Return the exact pair to the same queue only after the last reader is done. */
mp_surface_status mp_surface_release(mp_surface *s, uint64_t generation, uint64_t id);
/* BUSY leaves the queue alive if a copy or any acquired frame is outstanding. */
mp_surface_status mp_surface_destroy(mp_surface *s);

#ifdef __cplusplus
}
#endif
#endif
