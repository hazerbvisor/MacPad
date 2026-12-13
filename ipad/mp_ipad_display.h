#ifndef MACPAD_IPAD_DISPLAY_H
#define MACPAD_IPAD_DISPLAY_H

#include <stddef.h>
#include <stdint.h>

enum {
    MP_IPAD_EDGE = 64,
    MP_IPAD_STRIDE = MP_IPAD_EDGE * 4,
    MP_IPAD_BYTES = MP_IPAD_EDGE * MP_IPAD_STRIDE
};

/* Produce a 2x2 frame via guest traps and pack 32x32 nearest-neighbor tiles
   as BGRA8 for one Metal upload. On failure return 0 and leave out unchanged. */
int mp_ipad_display_probe(int reverse, uint8_t *out, size_t length);

#endif
