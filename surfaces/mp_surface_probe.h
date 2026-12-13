#ifndef MACPAD_SURFACE_PROBE_H
#define MACPAD_SURFACE_PROBE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MP_SURFACE_PROBE_WIDTH 2
#define MP_SURFACE_PROBE_HEIGHT 2
#define MP_SURFACE_PROBE_BYTES 16

/* Interpret a fixture, submit and acquire its pixels, then copy them out.
   Require exactly 16 bytes. Returns 1 on success, otherwise does not write.
   RGBA8 unorm, opaque, row-major from top left: red, green / blue, white. */
int mp_surface_probe_rgba(uint8_t *out, size_t length);

#ifdef __cplusplus
}
#endif
#endif
