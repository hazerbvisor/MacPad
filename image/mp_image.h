#ifndef MACPAD_MP_IMAGE_H
#define MACPAD_MP_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_IMAGE_SEGMENTS = 16, MP_IMAGE_DEPENDENCIES = 8, MP_IMAGE_NAME = 256,
    MP_IMAGE_EXECUTE = 2, MP_IMAGE_DYLIB = 6,
    MP_IMAGE_R = 1, MP_IMAGE_W = 2, MP_IMAGE_X = 4
};

typedef struct { uint32_t offset, size; } mp_image_span;
typedef struct {
    char name[17];
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t initprot, maxprot;
    uint8_t *bytes;
} mp_image_segment;

/* Only the fixture linker/loader may edit the contents. File spans are raw
 * offsets. Guest addresses include the slide, except the unmapped PAGEZERO.
 * Segment indices preserve load-command order, including PAGEZERO. */
typedef struct {
    const uint8_t *file;
    size_t size;
    uint32_t filetype;
    uint64_t base, entry, slide;
    size_t segment_count, dependency_count;
    mp_image_segment segments[MP_IMAGE_SEGMENTS];
    char install_name[MP_IMAGE_NAME], dependencies[MP_IMAGE_DEPENDENCIES][MP_IMAGE_NAME];
    mp_image_span rebase, bind, weak_bind, lazy_bind, exports;
    uint64_t init_addr; /* First 64-bit initializer pointer slot, not its value. */
    size_t init_count;
} mp_image;

/* Takes a fresh output object and borrows the immutable file until close.
 * Returns 1 on success, 0 on failure (output cleared). Never executes bytes.
 * Do not copy an open image or reuse its output without closing it first. */
int mp_image_open(mp_image *out, const uint8_t *file, size_t size, uint64_t slide);
void mp_image_close(mp_image *image);
/* After fixups, make __DATA_CONST guest-read-only. */
void mp_image_seal(mp_image *image);

/* Single-segment nonempty access; buffers must be separate from image storage.
 * Return 1 only on success. Failed operations never change the destination. */
int mp_image_fetch(void *image, uint64_t address, uint8_t *bytes, size_t length);
int mp_image_read(void *image, uint64_t address, uint8_t *bytes, size_t length);
int mp_image_write(void *image, uint64_t address, uint8_t *bytes, size_t length);

#ifdef __cplusplus
}
#endif
#endif
