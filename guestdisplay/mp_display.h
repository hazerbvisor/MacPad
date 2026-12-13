#ifndef MACPAD_MP_DISPLAY_H
#define MACPAD_MP_DISPLAY_H

#include "../surfaces/mp_surface.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Private MacPad fixture calls. No host pointers or Darwin service numbers.
 * X16=QUERY   -> X1=generation, X2=last frame ID, X3=width, X4=height, X5=format
 * X16=PUBLISH <- X1=generation, X2=next frame ID, X3=pixel VA, X4=stride, X5=format
 * X0 receives the status for both. Only successful QUERY also changes X1..X5. */
enum { MP_DISPLAY_QUERY = 0x4401, MP_DISPLAY_PUBLISH = 0x4402 };
typedef enum {
    MP_DISPLAY_OK = 0, MP_DISPLAY_INVALID = 1, MP_DISPLAY_DENIED = 2,
    MP_DISPLAY_STALE = 3, MP_DISPLAY_BUSY = 4, MP_DISPLAY_UNMAPPED = 5,
    MP_DISPLAY_NO_MEMORY = 6
} mp_display_status;

typedef struct mp_display mp_display;

/* Host only. Serialize all access, including completion callbacks.
 * Owner IDs are nonzero and must not be recycled in a session.
 * Each successful configuration invalidates pending and in-flight display
 * eligibility, even if the owner and dimensions stay the same. */
mp_display *mp_display_create(uint32_t owner, size_t width, size_t height);
mp_surface_status mp_display_configure(mp_display *d, uint32_t owner,
                                       size_t width, size_t height);
mp_surface_status mp_display_disconnect(mp_display *d, uint32_t owner);

/* Call at an intercepted fixture trap. The host supplies the scheduled
 * task ID and its checked guest read callback. Keep memory and X registers
 * stable and disjoint during submission. Never use X registers for identity.
 * A failed submission does not consume an ID. */
mp_display_status mp_display_dispatch(mp_display *d, uint32_t caller, uint64_t x[31],
                                      mp_surface_read read, void *context);

/* The latest acquired frame remains eligible until a newer acquisition,
 * invalidation or release. Check immediately before presenting. Regardless
 * of eligibility, release exactly once after the last reader finishes. */
mp_surface_status mp_display_acquire(mp_display *d, mp_surface_frame *frame);
int mp_display_current(const mp_display *d, uint64_t generation, uint64_t id);
mp_surface_status mp_display_release(mp_display *d, uint64_t generation, uint64_t id);
/* BUSY keeps d alive while a frame is held or a read is in progress. */
mp_surface_status mp_display_destroy(mp_display *d);

#ifdef __cplusplus
}
#endif
#endif
