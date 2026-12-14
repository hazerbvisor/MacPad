#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../bootsvc/mp_bootsvc.h"
#include "../../clockpage/mp_clockpage.h"
#include "../../guestargs/mp_entry.h"
#include "../../image/mp_image.h"
#include "source_image.h" /* Built from the pinned source. No binary inputs. */

enum {
    STACK_SIZE = 16384, FIRST_INSN = 5, MAX_EVENTS = 8, CPU_BUDGET = 2048,
    KDEBUG_TRAP = 179, SOURCE_STOP = 0x4d50
};
#define STACK_BASE UINT64_C(0x200000000)
#define APP_HEADER UINT64_C(0x300000000)
#define PREVIOUS_IMAGE UINT64_C(0x400000000)
#define CACHE_IMAGE UINT64_C(0x500000000)
#define USER_TICKS UINT64_C(0xf0123456789abcde)
#define TRACE_ID UINT32_C(0x1f070034)

typedef enum { QUIET, TRACED, TRACE_THEN_QUIET } trace_mode;

typedef struct {
    mp_image image;
    uint8_t stack[STACK_SIZE];
    mp_clockpage_t clock;
    mp_bootsvc_t trace;
    trace_mode mode;
    unsigned nsamples, markers, status_reads;
} harness;

static int fetch(void *opaque, uint64_t va, uint8_t *out, size_t n) {
    harness *h = opaque;
    return mp_image_fetch(&h->image, va, out, n);
}

static int in_stack(uint64_t va, size_t n) {
    return va >= STACK_BASE && va - STACK_BASE < STACK_SIZE &&
           n && n <= STACK_SIZE - (size_t)(va - STACK_BASE);
}

static int read_guest(void *opaque, uint64_t va, uint8_t *out, size_t n) {
    harness *h = opaque;
    if (in_stack(va, n)) {
        memcpy(out, h->stack + (size_t)(va - STACK_BASE), n);
        return 1;
    }
    if (va == MP_CLOCKPAGE_BASE + 0x100 && n == 4) {
        ++h->status_reads;
        if (h->mode != QUIET &&
            (h->mode != TRACE_THEN_QUIET || h->status_reads == 1))
            return mp_clockpage_read_traced(&h->clock, va, out, n);
        memset(out, 0, n);
        return 1;
    }
    return mp_clockpage_read(&h->clock, va, out, n);
}

/* Only the private stack is writable. No image data is accessible to
 * the guest in this prefix (getDyldMH computes an address, not a load). */
static int write_guest(void *opaque, uint64_t va, uint8_t *in, size_t n) {
    harness *h = opaque;
    if (!in_stack(va, n)) return 0;
    memcpy(h->stack + (size_t)(va - STACK_BASE), in, n);
    return 1;
}

static int check(uint64_t slide, uint64_t supplied_timestamp, unsigned skew,
                 trace_mode mode, int clock_changes) {
    harness h = {.mode = mode};
    mp_startup_t args;
    int pass = 0;
    uint64_t detail = 0;
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "source prefix: line %d, slide 0x%" PRIx64 \
            ", mode %d, %s, sp+%u, detail 0x%" PRIx64 " failed: %s\n", \
            __LINE__, slide, (int)mode, supplied_timestamp ? "supplied" : "clock", \
            skew, detail, #condition); goto close; } } while (0)

    EXPECT(mp_image_open(&h.image, source_image, sizeof(source_image), slide));
    EXPECT(h.image.filetype == MP_IMAGE_EXECUTE && !h.image.dependency_count &&
           !h.image.chained.size && !h.image.rebase.size && !h.image.bind.size &&
           h.image.text_addr == h.image.entry && h.image.text_size >= 4 * FIRST_INSN);
    /* All chosen virtual domains are well outside the bounded __TEXT mapping. */
    EXPECT(h.image.base < STACK_BASE && h.image.text_addr < STACK_BASE &&
           h.image.text_size < STACK_BASE - h.image.text_addr);
    mp_image_seal(&h.image);

    const char *const argv[] = {"source-prefix", NULL};
    const char *const env[] = {"MP=1", NULL};
    const char *const apple[] = {"executable_path=source-prefix", NULL};
    EXPECT(mp_startup_build(h.stack, sizeof(h.stack), STACK_BASE, APP_HEADER,
                            argv, env, apple, &args));
    EXPECT(in_stack(args.sp, 64) && args.sp >= STACK_BASE + skew);
    if (skew) {
        const size_t pos = (size_t)(args.sp - STACK_BASE);
        memmove(h.stack + pos - skew, h.stack + pos, 64);
        args.sp -= skew;
    }
    mp_entry_t decoded;
    EXPECT(mp_entry_decode_kernel(h.stack, sizeof(h.stack), STACK_BASE,
                                  args.sp, APP_HEADER, &decoded) &&
           decoded.args.argc == 1 && decoded.envc == 1 && decoded.applec == 1);

    EXPECT(mp_bootsvc_init(&h.trace) &&
           mp_bootsvc_set_time(&h.trace, UINT64_C(0x123456789a)) &&
           mp_clockpage_update(&h.clock, h.trace.ticks, UINT64_C(0x100000041)));

    mp_cpu c = {.sp = args.sp, .pc = h.image.entry, .nzcv = UINT32_C(0xa0000000)};
    c.x[0] = UINT64_C(0x987654321fedcba0);
    c.x[1] = PREVIOUS_IMAGE;
    c.x[2] = CACHE_IMAGE;
    c.x[3] = supplied_timestamp;
    c.x[29] = UINT64_C(0x89abcdef01234560);
    c.x[30] = UINT64_C(0x7abcdef012345600);
    for (unsigned i = 0; i != FIRST_INSN; ++i)
        EXPECT(mp_cpu_run_mapped(&c, 1, fetch, read_guest, write_guest, &h) ==
               MP_CPU_LIMIT);
    EXPECT(c.x[0] == args.sp && c.sp == (args.sp & ~UINT64_C(15)) &&
           c.x[1] == PREVIOUS_IMAGE && c.x[2] == CACHE_IMAGE &&
           c.x[3] == supplied_timestamp && c.x[29] == 0 && c.x[30] == 0 &&
           c.nzcv == UINT32_C(0xa0000000) && c.pc != h.image.entry + 20 &&
           c.pc >= h.image.text_addr && c.pc - h.image.text_addr < h.image.text_size);

    for (unsigned event = 0; event < MAX_EVENTS; ++event) {
        const mp_cpu_stop stop = mp_cpu_run_mapped(&c, CPU_BUDGET, fetch, read_guest,
                                                  write_guest, &h);
        mp_darwin_trap trap;
        detail = c.pc;
        EXPECT(stop == MP_CPU_SVC);
        EXPECT(mp_darwin_decode(&c, stop, fetch, &h, &trap));
        detail = trap.raw_x16;
        switch (trap.raw_x16) {
        case MP_CLOCKPAGE_ABSTIME:
            EXPECT(!supplied_timestamp && !h.status_reads && !h.markers &&
                   h.nsamples < (clock_changes ? 2u : 1u));
            EXPECT(mp_clockpage_handle(&h.clock, &c, stop, fetch, &h, &trap) ==
                   MP_DARWIN_RESUME);
            if (!h.nsamples++ && clock_changes)
                EXPECT(mp_clockpage_update(&h.clock, h.clock.absolute, h.clock.sleep + 13));
            break;
        case KDEBUG_TRAP:
            EXPECT(mode == TRACED && h.status_reads == 2 && h.markers++ == 0 &&
                   c.x[0] == TRACE_ID && !c.x[1] && !c.x[2] && !c.x[3] && !c.x[4]);
            EXPECT(mp_bootsvc_handle(&h.trace, &c, stop, fetch, write_guest, &h, &trap) ==
                   MP_DARWIN_RESUME);
            break;
        case SOURCE_STOP: /* Exact start prefix reached its next call boundary. */
            EXPECT(c.x[0] == args.sp && c.x[1] == PREVIOUS_IMAGE &&
                   c.x[2] == CACHE_IMAGE && c.x[3] == supplied_timestamp);
            EXPECT(c.x[4] == (supplied_timestamp ? supplied_timestamp :
                             h.clock.absolute + h.clock.sleep) && c.x[5] == h.image.base);
            EXPECT(h.nsamples == (supplied_timestamp ? 0u : clock_changes ? 2u : 1u) &&
                   h.status_reads == (mode == QUIET ? 1u : 2u) &&
                   h.markers == (mode == TRACED ? 1u : 0u) &&
                   h.trace.count == h.markers && !h.trace.dropped);
            if (h.markers)
                EXPECT(h.trace.events[0].code == TRACE_ID &&
                       h.trace.events[0].ticks == h.clock.absolute);
            pass = 1;
            goto close;
        default:
            EXPECT(0 && "unexpected trace or instruction boundary");
        }
    }
    EXPECT(0 && "ran out of guest events");
close:
    mp_image_close(&h.image);
    return pass;
#undef EXPECT
}

int main(void) {
    unsigned cases = 0;
    for (unsigned i = 0; i < 2; ++i) {
        const uint64_t slide = i ? UINT64_C(0x22540000) : UINT64_C(0x12600000);
        for (unsigned skew = 0; skew <= 8; skew += 8)
            for (int mode = QUIET; mode <= TRACE_THEN_QUIET; ++mode) {
                if (!check(slide, 0, skew, (trace_mode)mode, 0) ||
                    !check(slide, USER_TICKS, skew, (trace_mode)mode, 0) ||
                    !check(slide, 0, skew, (trace_mode)mode, 1)) return 1;
                cases += 3;
            }
    }
    printf("PASS: Apple public source-prefix startup, %u guest stops before inDyldCache; "
           "no shipping macOS or device execution\n", cases);
    return 0;
}
