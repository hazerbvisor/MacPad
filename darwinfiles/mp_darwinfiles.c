#include "mp_darwinfiles.h"

#include <string.h>

enum {
    OPEN = 5, CLOSE = 6, PREAD = 153, OPEN_NC = 398, CLOSE_NC = 399,
    PREAD_NC = 414, OPEN_AT = 463, OPEN_AT_NC = 464,
    NO_ENTRY = 2, BAD_FD = 9, BAD_ADDRESS = 14, NOT_DIR = 20, IS_DIR = 21,
    INVALID_ARG = 22, TOO_MANY = 24, NAME_TOO_LONG = 63,
    RESERVED = 2 /* private handle 1 becomes virtual fd 3 */
};
#define CARRY UINT32_C(0x20000000)

int mp_darwinfiles_init(mp_darwinfiles *t, uint32_t owner, const char *directory,
                        const mp_guestfs_file_t *files, size_t count) {
    if (!t || !owner || !directory || (count && !files) || count >= MP_GUESTFS_MAX_FILES)
        return 0;
    mp_guestfs_file_t entries[MP_GUESTFS_MAX_FILES];
    entries[0] = (mp_guestfs_file_t){owner, directory, NULL, 0};
    for (size_t i = 0; i < count; ++i) entries[i + 1] = files[i];
    mp_guestfs_t fs;
    if (mp_guestfs_init(&fs, entries, count + 1) != MP_GUESTFS_OK) return 0;
    const size_t n = fs.names[0];
    for (size_t i = 1; i < fs.count; ++i) {
        const char *path = fs.files[i].path;
        if (fs.files[i].owner != owner || fs.names[i] <= n + 1 ||
            memcmp(path, directory, n) || path[n] != '/' ||
            memchr(path + n + 1, '/', fs.names[i] - n - 1)) return 0;
    }
    *t = (mp_darwinfiles){fs, owner};
    return 1;
}

void mp_darwinfiles_clear(mp_darwinfiles *t) {
    if (t) *t = (mp_darwinfiles){0};
}

static mp_darwin_result reply(mp_cpu *c, uint64_t value, unsigned error) {
    c->x[0] = error ? error : value;
    c->x[1] = 0;
    c->nzcv = (c->nzcv & ~CARRY) | (error ? CARRY : 0);
    return MP_DARWIN_RESUME;
}

/* A virtual descriptor is task-local, never recycled in this session.
 * Entry zero represents the registered directory, not a readable file. */
static size_t index_of(const mp_guestfs_t *fs, uint64_t fd) {
    if (fd > INT32_MAX || fd <= RESERVED) return fs->count;
    for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
        if (fs->handles[i].id == fd - RESERVED) return fs->handles[i].file;
    return fs->count;
}

int mp_darwinfiles_view(const mp_darwinfiles *t, uint32_t owner, uint64_t fd,
                        mp_guestfs_file_t *out) {
    if (!t || !out || !owner || t->owner != owner || !t->fs.count ||
        t->fs.count > MP_GUESTFS_MAX_FILES) return 0;
    size_t i = index_of(&t->fs, fd);
    if (!i || i >= t->fs.count || t->fs.files[i].owner != owner) return 0;
    *out = t->fs.files[i];
    return 1;
}

static mp_darwin_result open_file(mp_darwinfiles *t, mp_cpu *c, int relative,
                                   mp_cpu_access read, void *ctx) {
    if (c->x[relative + 1] || c->x[relative + 2]) return MP_DARWIN_UNSUPPORTED;
    mp_guestfs_t *fs = &t->fs;
    uint8_t name[MP_GUESTFS_MAX_PATH + 1];
    size_t start = 0;
    if (relative) {
        size_t dir = index_of(fs, c->x[0]);
        if (dir) return reply(c, 0, dir == fs->count ? BAD_FD : NOT_DIR);
        if (fs->names[0] >= MP_GUESTFS_MAX_PATH) return reply(c, 0, NAME_TOO_LONG);
        start = fs->names[0] + 1;
        memcpy(name, fs->files[0].path, start - 1);
        name[start - 1] = '/';
    }
    /* Do not overread the terminator across a guest page boundary. */
    const uint64_t addr = c->x[relative];
    for (size_t pos = start; pos < sizeof name; ++pos) {
        const size_t i = pos - start;
        if (!addr || !read || i > UINT64_MAX - addr || read(ctx, addr + i, name + pos, 1) != 1)
            return reply(c, 0, BAD_ADDRESS);
        if (relative && name[pos] == '/') return reply(c, 0, INVALID_ARG);
        if (name[pos]) continue;
        if (!i) return reply(c, 0, NO_ENTRY);
        if (fs->last_id >= INT32_MAX - RESERVED) return reply(c, 0, TOO_MANY);
        uint32_t handle;
        size_t length;
        switch (mp_guestfs_open(fs, t->owner, name, pos, &handle, &length)) {
        case MP_GUESTFS_OK: return reply(c, handle + RESERVED, 0);
        case MP_GUESTFS_NOT_FOUND: return reply(c, 0, NO_ENTRY);
        case MP_GUESTFS_FULL: return reply(c, 0, TOO_MANY);
        default: return reply(c, 0, INVALID_ARG);
        }
    }
    return reply(c, 0, NAME_TOO_LONG);
}

static mp_darwin_result read_file(const mp_darwinfiles *t, mp_cpu *c,
                                   mp_cpu_access copyout, void *ctx) {
    const uint64_t addr = c->x[1], requested = c->x[2], offset = c->x[3];
    if (requested > MP_DARWINFILES_PAGE) return MP_DARWIN_UNSUPPORTED;
    const size_t file = index_of(&t->fs, c->x[0]);
    if (file == t->fs.count) return reply(c, 0, BAD_FD);
    if (!file) return reply(c, 0, IS_DIR);
    if (offset > INT64_MAX) return reply(c, 0, INVALID_ARG);
    if (!requested || offset >= t->fs.files[file].length) return reply(c, 0, 0);

    /* A short final page is an ordinary short read. Never pad it or let a
     * failed last chunk partially overwrite a guest page. */
    uint8_t page[MP_DARWINFILES_PAGE];
    size_t done = 0;
    while (done < requested) {
        const size_t remaining = (size_t)requested - done;
        const size_t n = remaining < MP_GUESTFS_MAX_READ ? remaining : MP_GUESTFS_MAX_READ;
        size_t got;
        if (mp_guestfs_pread(&t->fs, t->owner, (uint32_t)c->x[0] - RESERVED,
                             offset + done, page + done, n, &got) != MP_GUESTFS_OK)
            return reply(c, 0, BAD_FD);
        done += got;
        if (got < n) break;
    }
    if (done && (!addr || !copyout || done - 1 > UINT64_MAX - addr ||
                 copyout(ctx, addr, page, done) != 1)) return reply(c, 0, BAD_ADDRESS);
    return reply(c, done, 0);
}

mp_darwin_result mp_darwinfiles_handle(mp_darwinfiles *t, mp_cpu *c,
                                       mp_cpu_stop stop, mp_cpu_access fetch,
                                       mp_cpu_access read, mp_cpu_access copyout,
                                       void *ctx, mp_darwin_trap *trap) {
    if (!t || !t->owner || !t->fs.count || t->fs.count > MP_GUESTFS_MAX_FILES ||
        !mp_darwin_decode(c, stop, fetch, ctx, trap)) return MP_DARWIN_INVALID;
    switch (trap->raw_x16) {
    case OPEN: case OPEN_NC: return open_file(t, c, 0, read, ctx);
    case OPEN_AT: case OPEN_AT_NC: return open_file(t, c, 1, read, ctx);
    case PREAD: case PREAD_NC: return read_file(t, c, copyout, ctx);
    case CLOSE: case CLOSE_NC:
        if (index_of(&t->fs, c->x[0]) == t->fs.count ||
            mp_guestfs_close(&t->fs, t->owner, (uint32_t)c->x[0] - RESERVED) != MP_GUESTFS_OK)
            return reply(c, 0, BAD_FD);
        return reply(c, 0, 0);
    default: return MP_DARWIN_UNSUPPORTED;
    }
}
