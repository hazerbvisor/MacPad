#include "mp_ipad_display.h"

#include "../cpu/mp_cpu.h"
#include "../guestdata/mp_guestdata.h"
#include "../guestdisplay/mp_display.h"
#include "../guestinput/mp_input.h"

#include <string.h>

enum { OWNER = 1, ENTRY = 0x1000, ROW = 0x2000, INPUT = 0x3000 };

static int fetch(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_fetch(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int load(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_read(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int store(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    return mp_guestdata_write(ctx, a, b, n) == MP_GUESTDATA_OK;
}

static int packet(void *ctx, uint64_t a, const uint8_t *b, size_t n) {
    return mp_guestdata_write(ctx, a, b, n) == MP_GUESTDATA_OK;
}

#define MOVZ(r, v) (0xd2800000u | ((unsigned)(v) << 5) | (r))
#define SVC 0xd4001001u

static int produce(mp_display *d, int reverse) {
    /* A private fixture. Each UNORM16 coordinate supplies the low two
       color channels of a top pixel. Blue and white mark the lower edge. */
    const uint32_t words[] = {
        MOVZ(16, MP_DISPLAY_QUERY), SVC,
        0x91000442, /* add x2,x2,#1 */
        MOVZ(3, ROW), MOVZ(4, 16), MOVZ(6, INPUT),
        0x794010c7, 0x72bfe007, 0xb9000067, /* ldrh w7,[x6,#8]; add alpha; store */
        0x794014c7, 0x72bfe007, 0xb9000467, /* ldrh w7,[x6,#10]; add alpha; store */
        0x52bfffe7, 0xb9001067, /* movz w7,#0xffff,lsl #16; str w7,[x3,#16] */
        0x729fffe7, 0xb9001467, /* movk w7,#0xffff; str w7,[x3,#20] */
        MOVZ(16, MP_DISPLAY_PUBLISH), SVC,
        0xb5fffdc0, /* cbnz x0,ENTRY (-18 instructions) */
        0xd65f03c0
    };
    uint8_t code[sizeof words];
    for (size_t i = 0; i < sizeof code; ++i)
        code[i] = (uint8_t)(words[i / 4] >> (8 * (i % 4)));
    mp_guestdata_t mem;
    mp_guestdata_init(&mem);
    mp_input q;
    mp_input_init(&q);
    if (mp_guestdata_add(&mem, ENTRY, sizeof code, MP_GUESTDATA_RX, code) != MP_GUESTDATA_OK ||
        mp_guestdata_add(&mem, ROW, 8, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK ||
        mp_guestdata_add(&mem, ROW + 16, 8, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK ||
        mp_guestdata_add(&mem, INPUT, MP_INPUT_BYTES, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK ||
        mp_input_move(&q, (reverse ? 65280 : 255) / 65535.0,
                      (reverse ? 255 : 65280) / 65535.0) != MP_INPUT_OK ||
        mp_input_copy(&q, INPUT, packet, &mem) != MP_INPUT_OK)
        return 0;

    mp_cpu cpu = {.pc = ENTRY};
    for (int pass = 0; pass < 2; ++pass) {
        if (mp_cpu_run_mapped(&cpu, 2, fetch, load, store, &mem) != MP_CPU_SVC ||
            cpu.x[16] != MP_DISPLAY_QUERY ||
            mp_display_dispatch(d, OWNER, cpu.x, load, &mem) != MP_DISPLAY_OK ||
            mp_cpu_run_mapped(&cpu, 16, fetch, load, store, &mem) != MP_CPU_SVC ||
            cpu.x[16] != MP_DISPLAY_PUBLISH)
            return 0;
        if (!pass) {
            /* Invalidate the first draw. Require a fresh guest redraw, not
               the old pixel bytes or a fabricated host-side success. */
            const uint8_t zero[8] = {0};
            if (mp_display_configure(d, OWNER, 2, 2) != MP_SURFACE_OK ||
                mp_display_dispatch(d, OWNER, cpu.x, load, &mem) != MP_DISPLAY_STALE ||
                !packet(&mem, ROW, zero, 8) || !packet(&mem, ROW + 16, zero, 8) ||
                mp_cpu_run_mapped(&cpu, 1, fetch, load, store, &mem) != MP_CPU_LIMIT ||
                cpu.pc != ENTRY)
                return 0;
        } else if (mp_display_dispatch(d, OWNER, cpu.x, load, &mem) != MP_DISPLAY_OK ||
                   mp_cpu_run_mapped(&cpu, 2, fetch, load, store, &mem) != MP_CPU_EXIT)
            return 0;
    }
    return 1;
}

int mp_ipad_display_probe(int reverse, uint8_t *out, size_t length) {
    if (!out || length != MP_IPAD_BYTES || (reverse != 0 && reverse != 1)) return 0;
    mp_display *d = mp_display_create(OWNER, 2, 2);
    if (!d) return 0;
    uint8_t rgba[16];
    mp_surface_frame frame;
    int ok = produce(d, reverse) && mp_display_acquire(d, &frame) == MP_SURFACE_OK;
    if (ok) {
        ok = frame.width == 2 && frame.height == 2 && frame.bytes_per_row == 8 &&
             frame.generation == 2 && frame.id == 1 &&
             mp_display_current(d, frame.generation, frame.id);
        if (ok) memcpy(rgba, frame.pixels, sizeof rgba);
        if (mp_display_release(d, frame.generation, frame.id) != MP_SURFACE_OK) ok = 0;
    }
    if (mp_display_destroy(d) != MP_SURFACE_OK || !ok) return 0;
    const uint8_t expected[][16] = {
        {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255},
        {0,255,0,255, 255,0,0,255, 0,0,255,255, 255,255,255,255}
    };
    if (memcmp(rgba, expected[reverse], sizeof rgba)) return 0;
    /* No queue storage survives this call. The host owns the Metal buffer. */
    for (size_t y = 0; y < MP_IPAD_EDGE; ++y) {
        for (size_t x = 0; x < MP_IPAD_EDGE; ++x) {
            const uint8_t *p = rgba + 8 * (y >= MP_IPAD_EDGE / 2) + 4 * (x >= MP_IPAD_EDGE / 2);
            uint8_t *b = out + y * MP_IPAD_STRIDE + x * 4;
            b[0] = p[2];
            b[1] = p[1];
            b[2] = p[0];
            b[3] = p[3];
        }
    }
    return 1;
}
