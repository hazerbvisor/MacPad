#include "mp_surface_probe.h"
#include "mp_surface.h"

#include "../cpu/mp_cpu.h"
#include "../guestdata/mp_guestdata.h"

#include <string.h>

#define DATA UINT64_C(0x100004000)
#define ENTRY UINT64_C(0x100000200)

static int fetch(void *ctx, uint64_t address, uint8_t *out, size_t n) {
    return mp_guestdata_fetch(ctx, address, out, n) == MP_GUESTDATA_OK;
}

static int store(void *ctx, uint64_t address, uint8_t *bytes, size_t n) {
    return mp_guestdata_write(ctx, address, bytes, n) == MP_GUESTDATA_OK;
}

static int read_row(void *ctx, uint64_t address, uint8_t *out, size_t n) {
    return mp_guestdata_read(ctx, address, out, n) == MP_GUESTDATA_OK;
}

/* A small ARM64 guest writes red, green, blue and white into two separate
   regions. Eight bytes between rows and the final padding are not mapped. */
static int draw(mp_guestdata_t *memory) {
    uint8_t code[13 * 4];
    const uint32_t colors[] = {0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu};
    uint32_t words[13];
    for (size_t i = 0; i < 4; ++i) {
        uint32_t offset = (uint32_t)((i / 2) * 4 + i % 2);
        words[i * 3] = 0x52800001u | ((colors[i] & 65535u) << 5); /* movz w1 */
        words[i * 3 + 1] = 0x72a00001u | ((colors[i] >> 16) << 5); /* movk w1 */
        words[i * 3 + 2] = 0xb9000001u | (offset << 10); /* str w1,[x0,#...] */
    }
    words[12] = 0xd65f03c0u;
    for (size_t i = 0; i < sizeof code; ++i)
        code[i] = (uint8_t)(words[i / 4] >> (8 * (i % 4)));
    mp_guestdata_init(memory);
    if (mp_guestdata_add(memory, ENTRY, sizeof code, MP_GUESTDATA_RX, code) != MP_GUESTDATA_OK ||
        mp_guestdata_add(memory, DATA, 8, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK ||
        mp_guestdata_add(memory, DATA + 16, 8, MP_GUESTDATA_RW, NULL) != MP_GUESTDATA_OK)
        return 0;
    mp_cpu cpu = {.pc = ENTRY, .x = {DATA}};
    return mp_cpu_run_mapped(&cpu, 13, fetch, read_row, store, memory) == MP_CPU_EXIT;
}

int mp_surface_probe_rgba(uint8_t *out, size_t length) {
    mp_guestdata_t memory;
    if (!out || length != MP_SURFACE_PROBE_BYTES || !draw(&memory)) return 0;
    mp_surface *s = mp_surface_create(MP_SURFACE_PROBE_WIDTH, MP_SURFACE_PROBE_HEIGHT);
    if (!s) return 0;
    mp_surface_frame frame;
    const uint64_t generation = mp_surface_generation(s);
    if (mp_surface_submit(s, generation, 1, MP_SURFACE_RGBA8, DATA, 16, read_row, &memory)
            != MP_SURFACE_OK || mp_surface_acquire(s, &frame) != MP_SURFACE_OK) {
        (void)mp_surface_destroy(s);
        return 0;
    }
    uint8_t packed[MP_SURFACE_PROBE_BYTES];
    const int valid = frame.width == MP_SURFACE_PROBE_WIDTH &&
                      frame.height == MP_SURFACE_PROBE_HEIGHT &&
                      frame.bytes_per_row == MP_SURFACE_PROBE_WIDTH * 4 &&
                      frame.generation == generation && frame.id == 1;
    if (valid) memcpy(packed, frame.pixels, sizeof packed);
    const mp_surface_status released = mp_surface_release(s, frame.generation, frame.id);
    const mp_surface_status destroyed = mp_surface_destroy(s);
    if (!valid || released != MP_SURFACE_OK || destroyed != MP_SURFACE_OK) return 0;
    memcpy(out, packed, sizeof packed);
    return 1;
}
