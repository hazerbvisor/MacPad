#include "mp_guestdata.h"

#include <stdbool.h>
#include <string.h>

void mp_guestdata_init(mp_guestdata_t *data) {
    if (data) memset(data, 0, sizeof *data);
}

mp_guestdata_status_t mp_guestdata_add(mp_guestdata_t *data, uint64_t base,
                                      size_t length, mp_guestdata_mode_t mode,
                                      const void *initial) {
    if (!data || !length ||
        (mode != MP_GUESTDATA_RO && mode != MP_GUESTDATA_RW && mode != MP_GUESTDATA_RX))
        return MP_GUESTDATA_INVALID;
    if (length - 1 > UINT64_MAX - base)
        return MP_GUESTDATA_RANGE;
    if (data->count >= MP_GUESTDATA_REGIONS ||
        length > MP_GUESTDATA_CAPACITY - data->used)
        return MP_GUESTDATA_FULL;

    for (size_t i = 0; i < data->count; ++i) {
        const mp_guestdata_region_t *r = &data->regions[i];
        /* Test the distance between starts instead of forming exclusive ends.
         * The last byte at UINT64_MAX is a valid offset. */
        if (base < r->base ? r->base - base < length : base - r->base < r->length)
            return MP_GUESTDATA_OVERLAP;
    }

    uint8_t *dst = data->bytes + data->used;
    if (initial) memcpy(dst, initial, length);
    else memset(dst, 0, length);
    data->regions[data->count++] = (mp_guestdata_region_t){
        .base = base, .length = length, .index = data->used, .mode = mode
    };
    data->used += length;
    return MP_GUESTDATA_OK;
}

static const mp_guestdata_region_t *find_region(const mp_guestdata_t *data,
                                                uint64_t offset, size_t length) {
    for (size_t i = 0; i < data->count; ++i) {
        const mp_guestdata_region_t *r = &data->regions[i];
        if (offset < r->base) continue;
        const uint64_t delta = offset - r->base;
        if (delta < r->length && length <= r->length - delta)
            return r;
    }
    return NULL;
}

static mp_guestdata_status_t copy_out(const mp_guestdata_t *data, uint64_t offset,
                                      void *out, size_t length, bool fetch) {
    if (!data || !out || !length) return MP_GUESTDATA_INVALID;
    const mp_guestdata_region_t *r = find_region(data, offset, length);
    if (!r) return MP_GUESTDATA_RANGE;
    if (fetch && r->mode != MP_GUESTDATA_RX) return MP_GUESTDATA_NOT_EXECUTABLE;
    const size_t index = r->index + (size_t)(offset - r->base);
    memcpy(out, data->bytes + index, length);
    return MP_GUESTDATA_OK;
}

mp_guestdata_status_t mp_guestdata_read(const mp_guestdata_t *data,
                                        uint64_t offset, void *out, size_t length) {
    return copy_out(data, offset, out, length, false);
}

mp_guestdata_status_t mp_guestdata_fetch(const mp_guestdata_t *data,
                                         uint64_t address, void *out, size_t length) {
    return copy_out(data, address, out, length, true);
}

static mp_guestdata_status_t writable_index(const mp_guestdata_t *data, uint64_t offset,
                                            size_t length, size_t *index) {
    if (!data || !length) return MP_GUESTDATA_INVALID;
    const mp_guestdata_region_t *r = find_region(data, offset, length);
    if (!r) return MP_GUESTDATA_RANGE;
    if (r->mode != MP_GUESTDATA_RW) return MP_GUESTDATA_READ_ONLY;
    if (index) *index = r->index + (size_t)(offset - r->base);
    return MP_GUESTDATA_OK;
}

mp_guestdata_status_t mp_guestdata_check_write(const mp_guestdata_t *data,
                                               uint64_t offset, size_t length) {
    return writable_index(data, offset, length, NULL);
}

mp_guestdata_status_t mp_guestdata_write(mp_guestdata_t *data,
                                         uint64_t offset, const void *src, size_t length) {
    if (!src) return MP_GUESTDATA_INVALID;
    size_t index;
    const mp_guestdata_status_t status = writable_index(data, offset, length, &index);
    if (status != MP_GUESTDATA_OK) return status;
    memcpy(data->bytes + index, src, length);
    return MP_GUESTDATA_OK;
}
