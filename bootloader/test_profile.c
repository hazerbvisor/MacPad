#ifndef __APPLE__
#define _POSIX_C_SOURCE 200809L
#endif
#include "mp_bootloader.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    uint8_t data[32768];
    size_t calls, bytes, fail;
} source;

static int read_local(void *user, uint64_t offset, void *dst, size_t n) {
    source *file = user;
    assert(n && n <= 32 && offset <= sizeof file->data && n <= sizeof file->data - offset);
    /* The generated image has no other metadata. Never read code, data,
     * pointer slots, unrelated thread state, or payload past fixup starts. */
    assert(offset + n <= 656 || (offset == 912 && n == 8) ||
           (offset >= 928 && offset + n <= 944) ||
           (offset >= 12288 && offset + n <= 12360));
    file->bytes += n;
    file->calls++;
    if (file->calls == file->fail) return 0;
    memcpy(dst, file->data + offset, n);
    return 1;
}

static void empty(const mp_bl_report *out) {
    static const mp_bl_report zero = {0};
    assert(!memcmp(&zero, out, sizeof zero));
}

int main(int argc, char **argv) {
    source file = {0};
    mp_bl_report out;
    assert(argc == 2);
    int fd = open(argv[1], O_RDONLY);
    assert(fd >= 0);
    ssize_t size = read(fd, file.data, sizeof file.data);
    assert(size == 16384);
    assert(mp_bootloader_fd(fd, &out) && lseek(fd, 0, SEEK_CUR) == size);
    assert(close(fd) == 0);
    assert(!mp_bootloader_fd(-1, &out));
    empty(&out);
    assert(!mp_bootloader_fd(-1, NULL));
    assert(!mp_bootloader_path(NULL, &out));
    empty(&out);
    assert(!mp_bootloader_path(argv[1], NULL));
    assert(mp_bootloader_profile(read_local, &file, (uint64_t)size, &out));
    assert(out.count == 1 && out.bytes_read == file.bytes && out.bytes_read < 1024);
    const mp_bl_slice *s = mp_bootloader_slice(&out, 0);
    assert(s && !mp_bootloader_slice(&out, 1) && !mp_bootloader_slice(NULL, 0));
    assert(s->blockers == MP_BL_UNPINNED && s->has_entry && s->entry_in_text);
    assert(s->entry_offset == 1024 && s->pc == UINT64_C(0x102000400));
    assert(s->thread_state64_offset == 656); /* Only its PC was read. */
    assert(s->segment_count == 4 && mp_bootloader_segment(s, 1)->pointer_format == 6);
    assert(!mp_bootloader_segment(s, 4) && !mp_bootloader_segment(NULL, 0));
    size_t reads = file.calls;
    for (size_t fail = 1; fail <= reads; fail++) {
        file.fail = fail;
        file.calls = file.bytes = 0;
        memset(&out, 255, sizeof out);
        assert(!mp_bootloader_profile(read_local, &file, (uint64_t)size, &out));
        empty(&out);
    }
    assert(!mp_bootloader_profile(NULL, &file, 0, &out));
    empty(&out);
    assert(!mp_bootloader_profile(read_local, &file, (uint64_t)size, NULL));
    printf("PASS: %zu independent metadata read failures clear the complete report\n", reads);
    return 0;
}
