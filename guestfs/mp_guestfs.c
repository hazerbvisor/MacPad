#include "mp_guestfs.h"

#include <string.h>

/* No decoding, normalization, locale, or implicit terminator in guest paths. */
static int valid_path(const uint8_t *path, size_t n) {
    if (!path || n < 2 || n > MP_GUESTFS_MAX_PATH || path[0] != '/') return 0;
    size_t start = 1;
    for (size_t i = 1; i <= n; ++i) {
        if (i == n || path[i] == '/') {
            size_t len = i - start;
            if (!len || (len == 1 && path[start] == '.') ||
                (len == 2 && path[start] == '.' && path[start + 1] == '.'))
                return 0;
            start = i + 1;
        } else {
            uint8_t c = path[i];
            if (!(('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') ||
                  ('0' <= c && c <= '9') || c == '.' || c == '-' || c == '_'))
                return 0;
        }
    }
    return 1;
}

static size_t find_file(const mp_guestfs_t *fs, uint32_t owner,
                        const void *path, size_t n) {
    for (size_t i = 0; i < fs->count; ++i)
        if (fs->files[i].owner == owner && fs->names[i] == n &&
            !memcmp(fs->files[i].path, path, n)) return i;
    return fs->count;
}

mp_guestfs_status_t mp_guestfs_init(mp_guestfs_t *fs,
                                   const mp_guestfs_file_t *files, size_t count) {
    if (!fs || (count && !files)) return MP_GUESTFS_INVALID;
    if (count > MP_GUESTFS_MAX_FILES) return MP_GUESTFS_LIMIT;
    mp_guestfs_t fresh = {0};
    for (size_t i = 0; i < count; ++i) {
        const mp_guestfs_file_t *f = &files[i];
        if (!f->owner || !f->path || (f->length && !f->bytes)) return MP_GUESTFS_INVALID;
        if (f->length > MP_GUESTFS_MAX_FILE) return MP_GUESTFS_LIMIT;
        size_t n = 0;
        while (n <= MP_GUESTFS_MAX_PATH && f->path[n]) ++n;
        if (!valid_path((const uint8_t *)f->path, n) ||
            find_file(&fresh, f->owner, f->path, n) != fresh.count)
            return MP_GUESTFS_INVALID;
        fresh.files[i] = *f;
        fresh.names[i] = n;
        ++fresh.count;
    }
    *fs = fresh;
    return MP_GUESTFS_OK;
}

mp_guestfs_status_t mp_guestfs_open(mp_guestfs_t *fs, uint32_t owner,
                                   const void *path, size_t path_length,
                                   uint32_t *handle, size_t *length) {
    if (!fs || !owner || !handle || !length || !valid_path(path, path_length))
        return MP_GUESTFS_INVALID;
    size_t file = find_file(fs, owner, path, path_length);
    if (file == fs->count) return MP_GUESTFS_NOT_FOUND;
    if (fs->last_id == UINT32_MAX) return MP_GUESTFS_LIMIT;
    for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i) {
        if (fs->handles[i].id) continue;
        fs->handles[i].file = file;
        fs->handles[i].id = ++fs->last_id;
        *handle = fs->handles[i].id;
        *length = fs->files[file].length;
        return MP_GUESTFS_OK;
    }
    return MP_GUESTFS_FULL;
}

static size_t lookup(const mp_guestfs_t *fs, uint32_t owner, uint32_t handle) {
    for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
        if (fs->handles[i].id == handle && fs->files[fs->handles[i].file].owner == owner)
            return i;
    return MP_GUESTFS_MAX_HANDLES;
}

mp_guestfs_status_t mp_guestfs_pread(const mp_guestfs_t *fs, uint32_t owner,
                                    uint32_t handle, uint64_t offset,
                                    void *dst, size_t capacity, size_t *count) {
    if (!fs || !owner || !handle || !count || (capacity && !dst)) return MP_GUESTFS_INVALID;
    if (capacity > MP_GUESTFS_MAX_READ) return MP_GUESTFS_LIMIT;
    size_t slot = lookup(fs, owner, handle);
    if (slot == MP_GUESTFS_MAX_HANDLES) return MP_GUESTFS_BAD_HANDLE;
    const mp_guestfs_file_t *f = &fs->files[fs->handles[slot].file];
    if (offset > f->length) return MP_GUESTFS_RANGE;
    size_t remaining = f->length - (size_t)offset;
    size_t n = remaining < capacity ? remaining : capacity;
    if (n) memcpy(dst, (const uint8_t *)f->bytes + (size_t)offset, n);
    *count = n;
    return MP_GUESTFS_OK;
}

mp_guestfs_status_t mp_guestfs_close(mp_guestfs_t *fs, uint32_t owner, uint32_t handle) {
    if (!fs || !owner || !handle) return MP_GUESTFS_INVALID;
    size_t i = lookup(fs, owner, handle);
    if (i == MP_GUESTFS_MAX_HANDLES) return MP_GUESTFS_BAD_HANDLE;
    fs->handles[i].id = 0;
    return MP_GUESTFS_OK;
}

mp_guestfs_status_t mp_guestfs_task_exit(mp_guestfs_t *fs, uint32_t owner) {
    if (!fs || !owner) return MP_GUESTFS_INVALID;
    for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
        if (fs->handles[i].id && fs->files[fs->handles[i].file].owner == owner)
            fs->handles[i].id = 0;
    for (size_t i = 0; i < fs->count; ++i)
        if (fs->files[i].owner == owner) fs->files[i] = (mp_guestfs_file_t){0};
    return MP_GUESTFS_OK;
}
