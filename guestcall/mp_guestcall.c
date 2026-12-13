#include "mp_guestcall.h"

static mp_guestcall_status_t open_path(mp_guestfs_t *fs, const mp_guestdata_t *memory,
                                       uint32_t owner, const uint64_t *x,
                                       uint32_t *handle, size_t *length) {
    uint8_t path[MP_GUESTFS_MAX_PATH];
    if (!x[1]) return MP_GUESTCALL_INVALID;
    if (x[1] > sizeof path) return MP_GUESTCALL_LIMIT;
    if (mp_guestdata_read(memory, x[0], path, (size_t)x[1]) != MP_GUESTDATA_OK)
        return MP_GUESTCALL_SOURCE;
    return (mp_guestcall_status_t)mp_guestfs_open(fs, owner, path, (size_t)x[1],
                                                handle, length);
}

static mp_guestcall_status_t read_bytes(const mp_guestfs_t *fs, mp_guestdata_t *memory,
                                        uint32_t owner, uint32_t handle, uint64_t offset,
                                        uint64_t x[31], size_t exact) {
    uint8_t bytes[MP_GUESTFS_MAX_READ];
    if (x[3] > sizeof bytes) return MP_GUESTCALL_LIMIT;
    const size_t cap = (size_t)x[3];
    if (exact > cap) return MP_GUESTCALL_TOO_SMALL;
    if (cap && mp_guestdata_check_write(memory, x[2], cap) != MP_GUESTDATA_OK)
        return MP_GUESTCALL_DESTINATION;
    size_t count;
    mp_guestfs_status_t status = mp_guestfs_pread(fs, owner, handle, offset, bytes, cap, &count);
    if (status != MP_GUESTFS_OK) return (mp_guestcall_status_t)status;
    if (exact && count != exact) return MP_GUESTCALL_RANGE;
    if (count && mp_guestdata_write(memory, x[2], bytes, count) != MP_GUESTDATA_OK)
        return MP_GUESTCALL_DESTINATION;
    x[0] = count;
    return MP_GUESTCALL_OK;
}

mp_guestcall_status_t mp_guestcall_dispatch(mp_guestfs_t *fs, mp_guestdata_t *memory,
                                           uint32_t owner, uint64_t operation,
                                           uint64_t x[31]) {
    if (!fs || !memory || !owner || !x) return MP_GUESTCALL_INVALID;
    uint32_t handle;
    size_t length;
    switch (operation) {
    case MP_GUESTCALL_OPEN: {
        mp_guestcall_status_t status = open_path(fs, memory, owner, x, &handle, &length);
        if (status != MP_GUESTCALL_OK) return status;
        x[0] = handle;
        x[1] = length;
        return MP_GUESTCALL_OK;
    }
    case MP_GUESTCALL_CONFIG: {
        /* A host-only snapshot borrows immutable file data. Its transient
         * handle never escapes, leaks a slot or advances the live ID counter. */
        mp_guestfs_t local = *fs;
        mp_guestcall_status_t status = open_path(&local, memory, owner, x, &handle, &length);
        if (status != MP_GUESTCALL_OK) return status;
        if (!length) return MP_GUESTCALL_EMPTY;
        return read_bytes(&local, memory, owner, handle, 0, x, length);
    }
    case MP_GUESTCALL_PREAD:
    case MP_GUESTCALL_CLOSE:
        if (!x[0] || x[0] > UINT32_MAX) return MP_GUESTCALL_BAD_HANDLE;
        handle = (uint32_t)x[0];
        if (operation == MP_GUESTCALL_PREAD)
            return read_bytes(fs, memory, owner, handle, x[1], x, 0);
        mp_guestfs_status_t status = mp_guestfs_close(fs, owner, handle);
        if (status != MP_GUESTFS_OK) return (mp_guestcall_status_t)status;
        x[0] = 0;
        return MP_GUESTCALL_OK;
    default:
        return MP_GUESTCALL_INVALID;
    }
}
