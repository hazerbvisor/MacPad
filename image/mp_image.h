#ifndef MACPAD_MP_IMAGE_H
#define MACPAD_MP_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MP_IMAGE_SEGMENTS = 16, MP_IMAGE_DEPENDENCIES = 8, MP_IMAGE_NAME = 256,
    MP_IMAGE_EXECUTE = 2, MP_IMAGE_DYLIB = 6, MP_IMAGE_DYLINKER = 7,
    MP_IMAGE_R = 1, MP_IMAGE_W = 2, MP_IMAGE_X = 4
};

typedef struct { uint32_t offset, size; } mp_image_span;
typedef struct {
    char name[17];
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t initprot, maxprot; /* Current guest access and its ceiling. */
    uint8_t *bytes;
} mp_image_segment;

/* Only the fixture linker/loader may edit the contents. File spans are raw
 * offsets. Guest addresses include the slide, except the unmapped PAGEZERO.
 * Segment indices preserve load-command order, including PAGEZERO. */
typedef struct {
    const uint8_t *file;
    size_t size;
    uint32_t filetype;
    /* entry is a slid guest PC: LC_MAIN for an executable, LC_UNIXTHREAD
     * for the self-contained interpreter fixture, zero for a library. */
    uint64_t base, entry, slide;
    size_t segment_count, dependency_count;
    mp_image_segment segments[MP_IMAGE_SEGMENTS];
    /* ID_DYLIB or ID_DYLINKER. Metadata only, never host paths. */
    char install_name[MP_IMAGE_NAME], dependencies[MP_IMAGE_DEPENDENCIES][MP_IMAGE_NAME];
    /* Classic streams OR the modern chained+exports pair, never both.
     * The opt-in bootstrap fixture has chained metadata without exports.
     * Opening validates span boundaries only; the caller checks contents. */
    mp_image_span rebase, bind, weak_bind, lazy_bind, exports, chained;
    uint64_t init_addr; /* Guest table address, not its first value. */
    size_t init_count;
    int init_is_offset; /* u32 offsets from base, otherwise u64 guest pointers. */
    uint64_t data_addr, data_size, got_addr, got_size; /* Guest section bounds. */
    uint64_t text_addr, text_size; /* File-backed __TEXT,__text guest span. */
    int sealed;
    int linked; /* Set by the fixture linker only after applying all fixups. */
    char interpreter[MP_IMAGE_NAME]; /* Executable LC_LOAD_DYLINKER, else empty. */
    /* Only the opt-in bootstrap profile sets these. UUID is an identifier,
     * not a certificate or proof that input bytes can be trusted. */
    int bootstrap;
    uint8_t uuid[16];
    uint64_t const_addr, const_size; /* __DATA_CONST,__const guest span. */
} mp_image;

/* Takes a fresh output object and borrows the immutable file until close.
 * Returns 1 on success, 0 on failure (output cleared). Never executes bytes.
 * Do not copy an open image or reuse its output without closing it first.
 * One owner serializes access. Invalidate the address-space translation
 * cache on teardown/replacement, even if the next image has the same base. */
int mp_image_open(mp_image *out, const uint8_t *file, size_t size, uint64_t slide);
/* Alternative for the original four-segment MH_DYLINKER fixture only.
 * Same ownership/return contract. RX __text can be fetched before sealing
 * so guest code can prepare its own data. No host execution or link step. */
int mp_image_open_bootstrap(mp_image *out, const uint8_t *file, size_t size, uint64_t slide);
void mp_image_close(mp_image *image);
/* After fixups, permanently drop guest write access to __DATA_CONST and
 * permit ordinary image fetch until close. Idempotent. No host permissions change.
 * Once sealed, use checked transfers only; no raw segment or metadata edits. */
void mp_image_seal(mp_image *image);

/* Single-segment nonempty access; buffers must be separate from image storage.
 * Return 1 only on success. Failed operations never change the destination.
 * Only validated __text bytes may be fetched, after sealing for ordinary
 * images. Bootstrap stores are limited to the declared __data and, before
 * sealing, __const. No guest store can alter the instruction source. */
int mp_image_fetch(void *image, uint64_t address, uint8_t *bytes, size_t length);
int mp_image_read(void *image, uint64_t address, uint8_t *bytes, size_t length);
int mp_image_write(void *image, uint64_t address, uint8_t *bytes, size_t length);

#ifdef __cplusplus
}
#endif
#endif
