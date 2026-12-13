#ifndef __APPLE__
#define _POSIX_C_SOURCE 200809L
#endif

#include "mp_bootloader.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fd_read(void *user, uint64_t offset, void *dst, size_t length) {
    return pread(*(int *)user, dst, length, (off_t)offset) == (ssize_t)length;
}

#if defined(__APPLE__)
#define MP_MODIFIED st_mtimespec
#define MP_CHANGED st_ctimespec
#else
#define MP_MODIFIED st_mtim
#define MP_CHANGED st_ctim
#endif

static int same_time(struct timespec a, struct timespec b) {
    return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

int mp_bootloader_fd(int fd, mp_bl_report *out) {
    struct stat a, b;
    if (!out) return 0;
    if (fstat(fd, &a) || !S_ISREG(a.st_mode) || a.st_size <= 0 ||
        !mp_bootloader_profile(fd_read, &fd, (uint64_t)a.st_size, out) ||
        fstat(fd, &b) || a.st_dev != b.st_dev || a.st_ino != b.st_ino ||
        a.st_size != b.st_size || !same_time(a.MP_MODIFIED, b.MP_MODIFIED) ||
        !same_time(a.MP_CHANGED, b.MP_CHANGED)) {
        memset(out, 0, sizeof *out);
        return 0;
    }
    return 1;
}

int mp_bootloader_path(const char *path, mp_bl_report *out) {
    struct stat before, opened;
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (!path || lstat(path, &before) || !S_ISREG(before.st_mode)) return 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return 0;
    int ok = !fstat(fd, &opened) && opened.st_dev == before.st_dev &&
             opened.st_ino == before.st_ino && mp_bootloader_fd(fd, out);
    if (close(fd)) {
        memset(out, 0, sizeof *out);
        return 0;
    }
    return ok;
}
