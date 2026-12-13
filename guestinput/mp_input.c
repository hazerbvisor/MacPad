#include "mp_input.h"

#include <math.h>
#include <string.h>

void mp_input_init(mp_input *q) {
    if (q) {
        memset(q, 0, sizeof *q);
        q->focused = 1;
    }
}

static uint16_t unorm16(double value) {
    if (value <= 0) return 0;
    if (value >= 1) return UINT16_MAX;
    return (uint16_t)(value * UINT16_MAX + 0.5);
}

static mp_input_status enqueue(mp_input *q, mp_input_kind kind, uint8_t button,
                               uint8_t held, uint16_t x, uint16_t y) {
    if (q->copying) return MP_INPUT_BUSY;
    if (!q->focused) return MP_INPUT_UNFOCUSED;
    const int cancel = kind == MP_INPUT_CANCEL;
    const size_t pending = cancel ? 0 : q->count;
    const size_t tail = (q->head + pending) % MP_INPUT_CAPACITY;
    const size_t last = (tail + MP_INPUT_CAPACITY - 1) % MP_INPUT_CAPACITY;
    const int replace = kind == MP_INPUT_MOVE && pending &&
                        q->packets[last][12] == MP_INPUT_MOVE;
    const size_t count = pending + (replace ? 0 : 1);
    /* Every held button reserves one slot and one ID for its release.
       Reserve one more ID for cancellation; CANCEL needs no extra slot. */
    unsigned releases = 0;
    for (unsigned bits = held; bits; bits >>= 1) releases += bits & 1;
    if (count + releases > MP_INPUT_CAPACITY) return MP_INPUT_FULL;
    if (UINT64_MAX - q->sequence < releases + (cancel ? 1u : 2u))
        return MP_INPUT_EXHAUSTED;

    q->count = count;
    q->held = held;
    q->x = x;
    q->y = y;
    ++q->sequence;
    uint8_t *p = q->packets[replace ? last : tail];
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(q->sequence >> (8 * i));
    p[8] = (uint8_t)x;
    p[9] = (uint8_t)(x >> 8);
    p[10] = (uint8_t)y;
    p[11] = (uint8_t)(y >> 8);
    p[12] = (uint8_t)kind;
    p[13] = button;
    p[14] = held;
    p[15] = 0;
    return MP_INPUT_OK;
}

mp_input_status mp_input_move(mp_input *q, double x, double y) {
    if (!q || !isfinite(x) || !isfinite(y)) return MP_INPUT_INVALID;
    return enqueue(q, MP_INPUT_MOVE, 0, q->held, unorm16(x), unorm16(y));
}

mp_input_status mp_input_button(mp_input *q, unsigned button, int down) {
    if (!q || !button || button > MP_INPUT_BUTTONS || (down != 0 && down != 1))
        return MP_INPUT_INVALID;
    if (q->copying) return MP_INPUT_BUSY;
    if (!q->focused) return MP_INPUT_UNFOCUSED;
    const uint8_t mask = (uint8_t)(1u << (button - 1));
    if (((q->held & mask) != 0) == down) return MP_INPUT_INVALID;
    return enqueue(q, down ? MP_INPUT_DOWN : MP_INPUT_UP, (uint8_t)button,
                   q->held ^ mask, q->x, q->y);
}

mp_input_status mp_input_focus(mp_input *q, int focused) {
    if (!q || (focused != 0 && focused != 1)) return MP_INPUT_INVALID;
    if (q->copying) return MP_INPUT_BUSY;
    if (focused == q->focused) return MP_INPUT_OK;
    if (!focused) {
        mp_input_status status = enqueue(q, MP_INPUT_CANCEL, 0, 0, q->x, q->y);
        if (status != MP_INPUT_OK) return status;
    } else if (UINT64_MAX - q->sequence < 2) {
        return MP_INPUT_EXHAUSTED;
    }
    q->focused = (uint8_t)focused;
    return MP_INPUT_OK;
}

mp_input_status mp_input_copy(mp_input *q, uint64_t address,
                              mp_input_write write, void *context) {
    if (!q || !write || address > UINT64_MAX - (MP_INPUT_BYTES - 1))
        return MP_INPUT_INVALID;
    if (q->copying) return MP_INPUT_BUSY;
    if (!q->count) return MP_INPUT_EMPTY;
    q->copying = 1;
    const int result = write(context, address, q->packets[q->head], MP_INPUT_BYTES);
    q->copying = 0;
    if (result != 1) return MP_INPUT_UNMAPPED;
    q->head = (q->head + 1) % MP_INPUT_CAPACITY;
    --q->count;
    return MP_INPUT_OK;
}
