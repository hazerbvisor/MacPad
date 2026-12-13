#include "mp_display.h"

#include "../cpu/mp_cpu.h"
#include "../guestdata/mp_guestdata.h"
#include "../guestinput/mp_input.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(e) do { if (!(e)) { \
    fprintf(stderr, "guestdisplay line %d: %s\n", __LINE__, #e); exit(1); \
} } while (0)

enum { OWNER = 7, OTHER = 9, ENTRY = 0x1000, ROW = 0x2000, EVENT = 0x3000 };
#define MOVZ(r, v) (0xd2800000u | ((unsigned)(v) << 5) | (r))
#define SVC 0xd4001001u
#define ALPHA 0x72bfe007u /* movk w7,#0xff00,lsl #16 */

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

static void setup(mp_guestdata_t *mem) {
    /* The producer writes x, y, held buttons and sequence into four opaque
       pixels. CBNZ retries from QUERY on a failed PUBLISH. No host-supplied
       register arguments or writable guest instructions. */
    const uint32_t words[] = {
        MOVZ(16, MP_DISPLAY_QUERY), SVC,
        0x91000442, /* add x2,x2,#1 (frame ID) */
        MOVZ(3, ROW), MOVZ(4, 16), MOVZ(6, EVENT),
        0x794010c7, ALPHA, 0xb9000067, /* ldrh w7,[x6,#8];  ...; str w7,[x3] */
        0x794014c7, ALPHA, 0xb9000467, /* ldrh w7,[x6,#10]; ...; str w7,[x3,#4] */
        0x394038c7, ALPHA, 0xb9001067, /* ldrb w7,[x6,#14]; ...; str w7,[x3,#16] */
        0x394000c7, ALPHA, 0xb9001467, /* ldrb w7,[x6];     ...; str w7,[x3,#20] */
        MOVZ(16, MP_DISPLAY_PUBLISH), SVC,
        0xb5fffd80, /* cbnz x0,ENTRY (-20 instructions) */
        0xd65f03c0  /* ret */
    };
    uint8_t code[sizeof words];
    for (size_t i = 0; i < sizeof code; ++i)
        code[i] = (uint8_t)(words[i / 4] >> (8 * (i % 4)));
    mp_guestdata_init(mem);
    CHECK(mp_guestdata_add(mem, ENTRY, sizeof code, MP_GUESTDATA_RX, code) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(mem, ROW, 8, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(mem, ROW + 16, 8, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    CHECK(mp_guestdata_add(mem, EVENT, MP_INPUT_BYTES, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
}

static mp_surface_frame draw(mp_display *d, mp_guestdata_t *mem, int interrupt,
                             uint64_t epoch, uint64_t id, uint8_t held, uint8_t seq) {
    mp_cpu cpu = {.pc = ENTRY};
    mp_surface_frame frame;
    for (unsigned i = 0; i <= (unsigned)interrupt; ++i) {
        CHECK(mp_cpu_run_mapped(&cpu, 2, fetch, load, store, mem) == MP_CPU_SVC);
        CHECK(cpu.x[16] == MP_DISPLAY_QUERY);
        CHECK(mp_display_dispatch(d, OWNER, cpu.x, load, mem) == MP_DISPLAY_OK);
        CHECK(cpu.x[3] == 2 && cpu.x[4] == 2 && cpu.x[5] == MP_SURFACE_RGBA8);
        CHECK(mp_cpu_run_mapped(&cpu, 18, fetch, load, store, mem) == MP_CPU_SVC);
        CHECK(cpu.x[16] == MP_DISPLAY_PUBLISH);
        if (interrupt && i == 0) {
            /* Simulated occlusion between draw and publish. The guest must
               redraw without any new input, even after its old pixels vanish. */
            CHECK(mp_display_configure(d, OWNER, 2, 2) == MP_SURFACE_OK);
            CHECK(mp_display_dispatch(d, OWNER, cpu.x, load, mem) == MP_DISPLAY_STALE);
            CHECK(mp_display_acquire(d, &frame) == MP_SURFACE_EMPTY);
            uint8_t poison[8];
            memset(poison, 0x55, sizeof poison);
            CHECK(store(mem, ROW, poison, 8) && store(mem, ROW + 16, poison, 8));
            CHECK(mp_cpu_run_mapped(&cpu, 1, fetch, load, store, mem) == MP_CPU_LIMIT);
            CHECK(cpu.pc == ENTRY);
        } else {
            CHECK(mp_display_dispatch(d, OWNER, cpu.x, load, mem) == MP_DISPLAY_OK);
            CHECK(mp_cpu_run_mapped(&cpu, 2, fetch, load, store, mem) == MP_CPU_EXIT);
        }
    }
    CHECK(mp_display_acquire(d, &frame) == MP_SURFACE_OK);
    CHECK(frame.generation == epoch && frame.id == id && mp_display_current(d, epoch, id));
    CHECK(frame.width == 2 && frame.height == 2 && frame.bytes_per_row == 8);
    const uint8_t expected[] = {0,64,0,255, 255,191,0,255, held,0,0,255, seq,0,0,255};
    CHECK(memcmp(frame.pixels, expected, sizeof expected) == 0);
    return frame;
}

static void test_producer(void) {
    mp_display *d = mp_display_create(OWNER, 2, 2);
    mp_guestdata_t mem;
    mp_input q;
    setup(&mem);
    mp_input_init(&q);
    CHECK(d && mp_input_move(&q, 0.25, 0.75) == MP_INPUT_OK);
    CHECK(mp_input_copy(&q, EVENT, packet, &mem) == MP_INPUT_OK);
    const mp_surface_frame a = draw(d, &mem, 0, 1, 1, 0, 1);
    CHECK(mp_input_button(&q, 1, 1) == MP_INPUT_OK);
    CHECK(mp_input_copy(&q, EVENT, packet, &mem) == MP_INPUT_OK);
    const mp_surface_frame b = draw(d, &mem, 0, 1, 2, 1, 2);
    CHECK(!mp_display_current(d, a.generation, a.id));
    CHECK(mp_input_copy(&q, EVENT, packet, &mem) == MP_INPUT_EMPTY);
    const mp_surface_frame c = draw(d, &mem, 1, 2, 1, 1, 2);
    CHECK(!mp_display_current(d, b.generation, b.id));
    CHECK(a.pixels[8] == 0 && b.pixels[8] == 1 && !memcmp(b.pixels, c.pixels, 16));
    CHECK(mp_display_destroy(d) == MP_SURFACE_BUSY);
    CHECK(mp_display_release(d, a.generation, a.id) == MP_SURFACE_OK);
    CHECK(mp_display_release(d, b.generation, b.id) == MP_SURFACE_OK);
    CHECK(mp_display_current(d, c.generation, c.id));
    CHECK(mp_input_focus(&q, 0) == MP_INPUT_OK);
    CHECK(mp_input_copy(&q, EVENT, packet, &mem) == MP_INPUT_OK);
    const mp_surface_frame last = draw(d, &mem, 0, 2, 2, 0, 3);
    CHECK(mp_display_release(d, c.generation, c.id) == MP_SURFACE_OK);
    CHECK(mp_display_release(d, last.generation, last.id) == MP_SURFACE_OK);
    CHECK(!mp_display_current(d, last.generation, last.id));
    CHECK(mp_display_destroy(d) == MP_SURFACE_OK);
}

static int never(void *ctx, uint64_t a, uint8_t *b, size_t n) {
    (void)ctx; (void)a; (void)b; (void)n;
    CHECK(0);
    return 0;
}

static void reject(mp_display *d, uint32_t who, const uint64_t args[31],
                   mp_display_status error) {
    uint64_t x[31];
    memcpy(x, args, sizeof x);
    CHECK(mp_display_dispatch(d, who, x, never, NULL) == error && x[0] == error);
    CHECK(!memcmp(x + 1, args + 1, sizeof x - sizeof x[0]));
}

static void test_protocol(void) {
    mp_guestdata_t mem;
    setup(&mem);
    mp_display *d = mp_display_create(OWNER, 2, 2);
    CHECK(d && !mp_display_create(0, 2, 2) && !mp_display_create(OWNER, 4097, 1));
    mp_surface_frame f;
    uint64_t x[31] = {[16] = MP_DISPLAY_QUERY, [30] = UINT64_MAX};
    reject(d, 0, x, MP_DISPLAY_DENIED);
    reject(d, OTHER, x, MP_DISPLAY_DENIED);
    CHECK(mp_display_dispatch(d, OWNER, x, NULL, NULL) == MP_DISPLAY_OK);
    CHECK(x[1] == 1 && !x[2] && x[30] == UINT64_MAX);
    x[16] |= UINT64_C(1) << 32;
    reject(d, OWNER, x, MP_DISPLAY_INVALID);
    x[16] = MP_DISPLAY_PUBLISH;
    x[3] = ROW;
    x[4] = 16;
    reject(d, OWNER, x, MP_DISPLAY_INVALID); /* zero ID */
    x[2] = 1;
    reject(d, OTHER, x, MP_DISPLAY_DENIED);
    x[5] |= UINT64_C(1) << 32;
    reject(d, OWNER, x, MP_DISPLAY_INVALID);
    x[5] = MP_SURFACE_RGBA8;
    x[4] = 7;
    reject(d, OWNER, x, MP_DISPLAY_INVALID);
    x[4] = UINT64_MAX;
    reject(d, OWNER, x, MP_DISPLAY_INVALID);
    x[4] = 16;
    x[3] = UINT64_MAX - 22;
    reject(d, OWNER, x, MP_DISPLAY_INVALID);
    x[3] = ROW + 16; /* First row succeeds; second is unmapped. */
    CHECK(mp_display_dispatch(d, OWNER, x, load, &mem) == MP_DISPLAY_UNMAPPED);
    CHECK(mp_display_acquire(d, &f) == MP_SURFACE_EMPTY);
    x[3] = ROW;
    for (unsigned i = 1; i <= MP_SURFACE_SLOTS; ++i) {
        x[2] = i;
        CHECK(mp_display_dispatch(d, OWNER, x, load, &mem) == MP_DISPLAY_OK);
        reject(d, OWNER, x, MP_DISPLAY_STALE);
    }
    ++x[2];
    reject(d, OWNER, x, MP_DISPLAY_BUSY);
    CHECK(mp_display_configure(d, OTHER, 0, 1) == MP_SURFACE_INVALID);
    CHECK(mp_display_acquire(d, &f) == MP_SURFACE_OK && f.id == MP_SURFACE_SLOTS);
    CHECK(mp_display_dispatch(d, OWNER, x, load, &mem) == MP_DISPLAY_OK);
    CHECK(mp_display_disconnect(d, OTHER) == MP_SURFACE_STALE);
    CHECK(mp_display_current(d, f.generation, f.id));
    CHECK(mp_display_disconnect(d, OWNER) == MP_SURFACE_OK);
    CHECK(!mp_display_current(d, f.generation, f.id));
    CHECK(mp_display_release(d, f.generation, f.id) == MP_SURFACE_OK);
    CHECK(mp_display_acquire(d, &f) == MP_SURFACE_EMPTY);
    reject(d, OWNER, x, MP_DISPLAY_DENIED);
    reject(d, 0, x, MP_DISPLAY_DENIED);
    CHECK(mp_display_configure(d, OTHER, 1, 1) == MP_SURFACE_OK);
    reject(d, OWNER, x, MP_DISPLAY_DENIED);
    reject(d, OTHER, x, MP_DISPLAY_STALE);
    x[16] = MP_DISPLAY_QUERY;
    CHECK(mp_display_dispatch(d, OTHER, x, NULL, NULL) == MP_DISPLAY_OK);
    CHECK(x[1] == 3 && !x[2] && x[3] == 1 && x[4] == 1);
    x[16] = MP_DISPLAY_PUBLISH;
    x[2] = UINT64_MAX;
    x[3] = ROW;
    x[4] = 4;
    CHECK(mp_display_dispatch(d, OTHER, x, load, &mem) == MP_DISPLAY_OK);
    x[2] = 1;
    reject(d, OTHER, x, MP_DISPLAY_STALE);
    CHECK(mp_display_acquire(d, &f) == MP_SURFACE_OK && f.id == UINT64_MAX && f.width == 1);
    CHECK(mp_display_release(d, f.generation, f.id) == MP_SURFACE_OK);
    CHECK(mp_display_destroy(d) == MP_SURFACE_OK);
}

int main(void) {
    test_protocol();
    test_producer();
    puts("PASS: guest display ownership, rejection, retry and delayed release");
    puts("PASS: ARM64 input-driven pixels, stale publish and redraw without a new event");
    return 0;
}
