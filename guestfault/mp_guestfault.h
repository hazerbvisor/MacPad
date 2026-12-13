#ifndef MACPAD_MP_GUESTFAULT_H
#define MACPAD_MP_GUESTFAULT_H

#include "../scheduler/mp_scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Host-only first faults for one serialized scheduler session. */
enum {
    MP_GUESTFAULT_CAPACITY = MP_SCHED_CAPACITY,
    MP_GUESTFAULT_STOP = 1,
    MP_GUESTFAULT_SERVICE = 2
};
#define MP_GUESTFAULT_OUTSIDE UINT32_MAX

typedef enum {
    MP_GUESTFAULT_OK = 0,
    MP_GUESTFAULT_INVALID,
    MP_GUESTFAULT_DUPLICATE,
    MP_GUESTFAULT_FULL,
    MP_GUESTFAULT_NOT_FOUND
} mp_guestfault_status_t;

typedef struct {
    uint32_t task, pc_offset;
    uint8_t kind, operation, code, reserved;
} mp_guestfault_entry_t;

/* Entries [0,count) are in first-failure order. Treat as read-only. */
typedef struct {
    mp_guestfault_entry_t entries[MP_GUESTFAULT_CAPACITY];
    size_t count;
} mp_guestfault_t;

void mp_guestfault_init(mp_guestfault_t *log);

/* Pass only scheduler task IDs, guest image ranges and host-defined reason IDs.
 * The image must contain 1..UINT32_MAX bytes and not wrap. An out-of-image
 * PC records MP_GUESTFAULT_OUTSIDE. For a failed service call use the address
 * of the trapping instruction, not the resume PC after the trap.
 * STOP requires operation zero; SERVICE requires a known operation 1..255.
 * The failure code is 1..255. All non-OK returns leave the log unchanged. */
mp_guestfault_status_t mp_guestfault_record(mp_guestfault_t *log, uint32_t task,
                                            uint64_t image_base, uint64_t image_size,
                                            uint64_t guest_pc, uint64_t kind,
                                            uint64_t operation, uint64_t code);

/* Copy one entry into a disjoint host buffer. Failure leaves out unchanged. */
mp_guestfault_status_t mp_guestfault_get(const mp_guestfault_t *log, uint32_t task,
                                         mp_guestfault_entry_t *out);

#ifdef __cplusplus
}
#endif
#endif
