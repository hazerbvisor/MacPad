#include "mp_surface.h"

#include <stdbool.h>
#include <stdlib.h>

enum { MAX_EDGE = 4096, MAX_FRAME = 32 * 1024 * 1024, MAX_STRIDE = 65536 };

typedef struct {
    enum { FREE, READY, HELD } state;
    uint8_t *storage;
    uint64_t generation, id;
} slot;

struct mp_surface {
    size_t width, height;
    uint64_t generation, last;
    bool copying;
    slot slots[MP_SURFACE_SLOTS];
};

static bool valid_size(size_t width, size_t height) {
    return width && height && width <= MAX_EDGE && height <= MAX_EDGE &&
           height <= MAX_FRAME / (4 * width);
}

mp_surface *mp_surface_create(size_t width, size_t height) {
    if (!valid_size(width, height)) return NULL;
    mp_surface *s = malloc(sizeof *s);
    if (s) *s = (mp_surface){.width = width, .height = height, .generation = 1};
    return s;
}

uint64_t mp_surface_generation(const mp_surface *s) {
    return s ? s->generation : 0;
}

static void discard(slot *p) {
    free(p->storage);
    *p = (slot){0};
}

mp_surface_status mp_surface_resize(mp_surface *s, size_t width, size_t height) {
    if (!s || !valid_size(width, height) || s->generation == UINT64_MAX)
        return MP_SURFACE_INVALID;
    if (s->copying) return MP_SURFACE_BUSY;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i)
        if (s->slots[i].state != HELD) discard(&s->slots[i]);
    s->width = width;
    s->height = height;
    s->last = 0;
    ++s->generation;
    return MP_SURFACE_OK;
}

mp_surface_status mp_surface_submit(mp_surface *s, uint64_t generation,
                                    uint64_t id, unsigned format,
                                    uint64_t address, size_t stride,
                                    mp_surface_read read, void *context) {
    if (!s || !read || !id || format != MP_SURFACE_RGBA8) return MP_SURFACE_INVALID;
    if (s->copying) return MP_SURFACE_BUSY;
    if (generation != s->generation || id <= s->last) return MP_SURFACE_STALE;

    const size_t row = s->width * 4;
    if (stride < row || stride > MAX_STRIDE ||
        (uint64_t)(s->height - 1) * stride + row - 1 > UINT64_MAX - address)
        return MP_SURFACE_INVALID;

    slot *dst = NULL;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i) {
        if (s->slots[i].state == FREE) {
            dst = &s->slots[i];
            break;
        }
    }
    if (!dst) return MP_SURFACE_BUSY;
    /* Free storage is always the current size. Resize evicts unheld slots;
       completion discards any held storage from an earlier generation. */
    if (!dst->storage) dst->storage = malloc(row * s->height);
    if (!dst->storage) return MP_SURFACE_NO_MEMORY;
    s->copying = true;
    for (size_t y = 0; y < s->height; ++y) {
        if (read(context, address + y * stride, dst->storage + y * row, row) != 1) {
            s->copying = false;
            return MP_SURFACE_UNMAPPED;
        }
    }
    s->copying = false;
    dst->generation = generation;
    dst->id = s->last = id;
    dst->state = READY;
    return MP_SURFACE_OK;
}

mp_surface_status mp_surface_acquire(mp_surface *s, mp_surface_frame *out) {
    if (!s || !out) return MP_SURFACE_INVALID;
    if (s->copying) return MP_SURFACE_BUSY;
    slot *latest = NULL;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i) {
        slot *p = &s->slots[i];
        if (p->state == READY) {
            if (!latest || p->id > latest->id) latest = p;
            p->state = FREE;
        }
    }
    if (!latest) return MP_SURFACE_EMPTY;
    latest->state = HELD;
    *out = (mp_surface_frame){latest->generation, latest->id, s->width, s->height,
                              s->width * 4, latest->storage};
    return MP_SURFACE_OK;
}

mp_surface_status mp_surface_release(mp_surface *s, uint64_t generation, uint64_t id) {
    if (!s) return MP_SURFACE_INVALID;
    if (s->copying) return MP_SURFACE_BUSY;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i) {
        slot *p = &s->slots[i];
        if (p->state == HELD && p->generation == generation && p->id == id) {
            if (generation != s->generation) discard(p);
            else p->state = FREE;
            return MP_SURFACE_OK;
        }
    }
    return MP_SURFACE_STALE;
}

mp_surface_status mp_surface_destroy(mp_surface *s) {
    if (!s) return MP_SURFACE_INVALID;
    if (s->copying) return MP_SURFACE_BUSY;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i)
        if (s->slots[i].state == HELD) return MP_SURFACE_BUSY;
    for (size_t i = 0; i < MP_SURFACE_SLOTS; ++i) discard(&s->slots[i]);
    free(s);
    return MP_SURFACE_OK;
}
