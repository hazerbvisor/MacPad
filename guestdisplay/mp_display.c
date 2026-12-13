#include "mp_display.h"

#include <stdlib.h>

struct mp_display {
    mp_surface *queue;
    uint32_t owner;
    size_t width, height;
    uint64_t last, acquired;
};

mp_display *mp_display_create(uint32_t owner, size_t width, size_t height) {
    if (!owner) return NULL;
    mp_display *d = malloc(sizeof *d);
    if (!d) return NULL;
    *d = (mp_display){.queue = mp_surface_create(width, height),
                      .owner = owner, .width = width, .height = height};
    if (!d->queue) {
        free(d);
        return NULL;
    }
    return d;
}

static mp_surface_status reset(mp_display *d, uint32_t owner, size_t w, size_t h) {
    const mp_surface_status status = mp_surface_resize(d->queue, w, h);
    if (status == MP_SURFACE_OK) {
        d->owner = owner;
        d->width = w;
        d->height = h;
        d->last = d->acquired = 0;
    }
    return status;
}

mp_surface_status mp_display_configure(mp_display *d, uint32_t owner,
                                       size_t width, size_t height) {
    if (!d || !owner) return MP_SURFACE_INVALID;
    return reset(d, owner, width, height);
}

mp_surface_status mp_display_disconnect(mp_display *d, uint32_t owner) {
    if (!d || !owner) return MP_SURFACE_INVALID;
    if (d->owner != owner) return MP_SURFACE_STALE;
    return reset(d, 0, d->width, d->height);
}

static mp_display_status publish(mp_display *d, const uint64_t x[31],
                                 mp_surface_read read, void *context) {
    /* Reject before narrowing, including a format with stray upper bits. */
    if (x[4] > SIZE_MAX || x[5] != MP_SURFACE_RGBA8) return MP_DISPLAY_INVALID;
    const uint64_t id = x[2];
    switch (mp_surface_submit(d->queue, x[1], id, MP_SURFACE_RGBA8, x[3],
                              (size_t)x[4], read, context)) {
    case MP_SURFACE_OK:
        d->last = id;
        return MP_DISPLAY_OK;
    case MP_SURFACE_STALE: return MP_DISPLAY_STALE;
    case MP_SURFACE_BUSY: return MP_DISPLAY_BUSY;
    case MP_SURFACE_UNMAPPED: return MP_DISPLAY_UNMAPPED;
    case MP_SURFACE_NO_MEMORY: return MP_DISPLAY_NO_MEMORY;
    default: return MP_DISPLAY_INVALID;
    }
}

mp_display_status mp_display_dispatch(mp_display *d, uint32_t caller, uint64_t x[31],
                                      mp_surface_read read, void *context) {
    if (!x) return MP_DISPLAY_INVALID;
    mp_display_status status = MP_DISPLAY_INVALID;
    if (d) {
        if (!caller || caller != d->owner) {
            status = MP_DISPLAY_DENIED;
        } else if (x[16] == MP_DISPLAY_QUERY) {
            x[1] = mp_surface_generation(d->queue);
            x[2] = d->last;
            x[3] = d->width;
            x[4] = d->height;
            x[5] = MP_SURFACE_RGBA8;
            status = MP_DISPLAY_OK;
        } else if (x[16] == MP_DISPLAY_PUBLISH) {
            status = publish(d, x, read, context);
        }
    }
    x[0] = status;
    return status;
}

mp_surface_status mp_display_acquire(mp_display *d, mp_surface_frame *frame) {
    if (!d) return MP_SURFACE_INVALID;
    const mp_surface_status status = mp_surface_acquire(d->queue, frame);
    if (status == MP_SURFACE_OK) d->acquired = frame->id;
    return status;
}

int mp_display_current(const mp_display *d, uint64_t generation, uint64_t id) {
    return d && id && d->acquired == id && mp_surface_generation(d->queue) == generation;
}

mp_surface_status mp_display_release(mp_display *d, uint64_t generation, uint64_t id) {
    if (!d) return MP_SURFACE_INVALID;
    const mp_surface_status status = mp_surface_release(d->queue, generation, id);
    if (status == MP_SURFACE_OK && mp_display_current(d, generation, id))
        d->acquired = 0;
    return status;
}

mp_surface_status mp_display_destroy(mp_display *d) {
    if (!d) return MP_SURFACE_INVALID;
    const mp_surface_status status = mp_surface_destroy(d->queue);
    if (status == MP_SURFACE_OK) free(d);
    return status;
}
