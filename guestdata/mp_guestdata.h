#ifndef MP_GUESTDATA_H
#define MP_GUESTDATA_H

#include <stddef.h>
#include <stdint.h>

#define MP_GUESTDATA_CAPACITY 4096u
#define MP_GUESTDATA_REGIONS 8u

typedef enum {
    MP_GUESTDATA_OK = 0,
    MP_GUESTDATA_INVALID,
    MP_GUESTDATA_RANGE,
    MP_GUESTDATA_READ_ONLY,
    MP_GUESTDATA_OVERLAP,
    MP_GUESTDATA_FULL,
    MP_GUESTDATA_NOT_EXECUTABLE
} mp_guestdata_status_t;

/* Mutually exclusive guest permissions, not a bitmask. */
typedef enum {
    MP_GUESTDATA_RO = 1,
    MP_GUESTDATA_RW = 2,
    MP_GUESTDATA_RX = 4
} mp_guestdata_mode_t;

/* Host-owned, fixed-size storage. Only the implementation edits these fields. */
typedef struct {
    uint64_t base;
    size_t length;
    size_t index;
    mp_guestdata_mode_t mode;
} mp_guestdata_region_t;

typedef struct {
    mp_guestdata_region_t regions[MP_GUESTDATA_REGIONS];
    size_t count, used;
    uint8_t bytes[MP_GUESTDATA_CAPACITY];
} mp_guestdata_t;

/* Initialize before first use. Reinitializing discards all previous regions. */
void mp_guestdata_init(mp_guestdata_t *data);

/* Copies length bytes from initial, or fills with zero if initial == NULL. */
mp_guestdata_status_t mp_guestdata_add(mp_guestdata_t *data, uint64_t base,
                                      size_t length, mp_guestdata_mode_t mode,
                                      const void *initial);

/* A transfer must be nonempty and fully inside a single region. The caller
 * supplies a valid separate host buffer of at least length bytes. */
mp_guestdata_status_t mp_guestdata_read(const mp_guestdata_t *data,
                                        uint64_t offset, void *out, size_t length);
mp_guestdata_status_t mp_guestdata_write(mp_guestdata_t *data,
                                         uint64_t offset, const void *src, size_t length);

/* Validate an entire write without changing memory or reserving a region.
 * Callers must keep the mapping stable until the subsequent write. */
mp_guestdata_status_t mp_guestdata_check_write(const mp_guestdata_t *data,
                                               uint64_t offset, size_t length);

/* Copy guest instruction bytes from one RX region without executing them.
 * RO and RW regions return MP_GUESTDATA_NOT_EXECUTABLE. Like read, fetch
 * leaves out unchanged on failure; alignment is the guest CPU's concern. */
mp_guestdata_status_t mp_guestdata_fetch(const mp_guestdata_t *data,
                                         uint64_t address, void *out, size_t length);

#endif
