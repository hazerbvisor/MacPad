#ifndef MACPAD_MP_BOOTSTOP_H
#define MACPAD_MP_BOOTSTOP_H

#include "../bootroute/mp_bootroute.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_BOOTSTOP_LINE_BYTES = 160 };

/* Format a single, sticky terminal failure before close. Returns the number
 * of bytes (excluding NUL), or 0 with no output changes for a live route,
 * guest exit, invalid input or insufficient capacity. Input route and its
 * image metadata must be live, stable and disjoint from out.
 *
 * This only normalizes existing observations. It does not decode or run
 * instructions, fetch guest bytes, authorize an image, or attest a boot. */
size_t mp_bootstop_format(const mp_bootroute *r, char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
