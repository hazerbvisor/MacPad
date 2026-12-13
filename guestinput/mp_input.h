#ifndef MACPAD_GUEST_INPUT_H
#define MACPAD_GUEST_INPUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MP_INPUT_CAPACITY = 32, MP_INPUT_BYTES = 16, MP_INPUT_BUTTONS = 5 };
typedef enum {
    MP_INPUT_MOVE = 1, MP_INPUT_DOWN, MP_INPUT_UP, MP_INPUT_CANCEL
} mp_input_kind;
typedef enum {
    MP_INPUT_OK, MP_INPUT_INVALID, MP_INPUT_UNFOCUSED, MP_INPUT_FULL,
    MP_INPUT_EXHAUSTED, MP_INPUT_EMPTY, MP_INPUT_UNMAPPED, MP_INPUT_BUSY
} mp_input_status;

/* One host-owned queue per fixture. Serialize access. Fields are private
   to the implementation; initialize only for a new, idle session. */
typedef struct {
    uint8_t packets[MP_INPUT_CAPACITY][MP_INPUT_BYTES];
    size_t head, count;
    uint64_t sequence;
    uint16_t x, y;
    uint8_t held, focused, copying;
} mp_input;

/* Write a complete packet to a checked guest mapping. Exactly 1 commits;
   otherwise leave memory unchanged. Do not retain the bytes or reset the
   session from the callback. */
typedef int (*mp_input_write)(void *, uint64_t, const uint8_t *, size_t);

void mp_input_init(mp_input *q);
/* Top-left origin. Finite x/y are clamped to [0,1] and quantized to UNORM16. */
mp_input_status mp_input_move(mp_input *q, double x, double y);
/* Button 1..5. Down must be 1 (press) or 0 (release). */
mp_input_status mp_input_button(mp_input *q, unsigned button, int down);
/* Focus loss supersedes pending packets with a release-all CANCEL. */
mp_input_status mp_input_focus(mp_input *q, int focused);
mp_input_status mp_input_copy(mp_input *q, uint64_t address,
                              mp_input_write write, void *context);

#ifdef __cplusplus
}
#endif
#endif
