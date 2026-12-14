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
    KDEBUG_TRAP = 179, SOURCE_STOP = 0x4d50, SOURCE_REBASE = 0x4d52,
    HEADER_FLAGS = 24, HEADER_FLAGS_SIZE = 4, COMMAND_LIMIT = 128,
    SOURCE_BLOCK_DISPOSE = 0x4d64, SOURCE_GET_SLIDE = 0x4d66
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
    unsigned nsamples, markers, status_reads, flags_reads;
    int cache_bit, deny_flags;
    size_t header_bytes, command_reads, command_count;
    size_t closure_calls, chain_index;
    size_t command_offset[COMMAND_LIMIT];
    uint8_t command_seen[COMMAND_LIMIT];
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
    /* In the explicit cache proof, authorize just the flags word of
     * this source-built image. Accept a compiler's narrowed read, but
     * no neighboring header or segment bytes. */
    const uint64_t flags_va = h->image.base + HEADER_FLAGS;
    if (h->cache_bit >= 0 && va >= flags_va &&
        va - flags_va < HEADER_FLAGS_SIZE && n && n <= HEADER_FLAGS_SIZE - (va - flags_va)) {
        ++h->flags_reads;
        return !h->deny_flags && mp_image_read(&h->image, va, out, n);
    }
    /* Only the explicit rebase checkpoint may read the already-validated
     * header and load commands. It cannot read section bodies or LINKEDIT. */
    if (h->header_bytes && h->flags_reads == 1 && va >= h->image.base &&
        va - h->image.base < h->header_bytes && n && n <= h->header_bytes - (va - h->image.base)) {
        if (!mp_image_read(&h->image, va, out, n)) return 0;
        ++h->command_reads;
        const uint64_t offset = va - h->image.base;
        for (size_t i = 0; i < h->command_count; ++i)
            if (n >= 4 && h->command_offset[i] >= offset &&
                h->command_offset[i] - offset <= n - 4)
                h->command_seen[i] = 1;
        return 1;
    }
    return mp_clockpage_read(&h->clock, va, out, n);
}

/* Only the private stack is writable, not the reference image. */
static int write_guest(void *opaque, uint64_t va, uint8_t *in, size_t n) {
    harness *h = opaque;
    if (!in_stack(va, n)) return 0;
    memcpy(h->stack + (size_t)(va - STACK_BASE), in, n);
    return 1;
}

#ifdef MP_SOURCE_REBASE_STOP
static uint32_t u32(const uint8_t *raw)
{
    return (uint32_t)raw[0] | (uint32_t)raw[1] << 8 |
           (uint32_t)raw[2] << 16 | (uint32_t)raw[3] << 24;
}
#endif

#ifdef MP_SOURCE_BLOCKS_STACK
static int stack_byref(const uint8_t stack[STACK_SIZE], uint64_t address, uint64_t kind)
{
    /* The compatible public runtime only reads the common 24-byte header.
     * Permit the one observed non-escaping 32-byte stack record, not heap
     * reference counts, pointer chains, weak, GC or Objective-C objects. */
    if (kind != 8 || (address & 7) || !in_stack(address, 32)) return 0;
    const uint8_t *byref = stack + (size_t)(address - STACK_BASE);
    const uint64_t forwarding = (uint64_t)u32(byref + 8) |
                                (uint64_t)u32(byref + 12) << 32;
    return forwarding == address && !u32(byref + 16) && u32(byref + 20) == 32;
}

static int guard_controls(void)
{
    uint8_t stack[STACK_SIZE] = {0};
    const uint64_t address = STACK_BASE + 128;
    uint8_t *obj = stack + (size_t)(address - STACK_BASE);
    for (unsigned i = 0; i < 8; ++i) obj[8 + i] = (uint8_t)(address >> (8 * i));
    obj[20] = 32;
    if (!stack_byref(stack, address, 8) || stack_byref(stack, address, 7) ||
        stack_byref(stack, address + 1, 8) ||
        stack_byref(stack, STACK_BASE + STACK_SIZE - 24, 8)) return 0;
    obj[8] ^= 8;
    if (stack_byref(stack, address, 8)) return 0;
    obj[8] ^= 8;
    obj[19] = 1; /* BLOCK_NEEDS_FREE, bit 24. */
    if (stack_byref(stack, address, 8)) return 0;
    obj[19] = 0;
    obj[20] = 24;
    return !stack_byref(stack, address, 8);
}
#endif

static int check(uint64_t slide, uint64_t supplied_timestamp, unsigned skew,
                 trace_mode mode, int clock_changes, int cache_bit, int deny_flags) {
    harness h = {.mode = mode, .cache_bit = cache_bit, .deny_flags = deny_flags,
                 .chain_index = SIZE_MAX};
    uint8_t *controlled = NULL;
    const uint8_t *file = source_image;
    mp_startup_t args;
    int pass = 0;
    uint64_t detail = 0;
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "source prefix: line %d, slide 0x%" PRIx64 \
            ", trace %d, cache flag %d, %s, sp+%u, detail 0x%" PRIx64 " failed: %s\n", \
            __LINE__, slide, (int)mode, cache_bit, supplied_timestamp ? "supplied" : "clock", \
            skew, detail, #condition); goto close; } } while (0)

    const size_t flag_byte = HEADER_FLAGS + HEADER_FLAGS_SIZE - 1;
    EXPECT(sizeof(source_image) > flag_byte && !(source_image[flag_byte] & 0x80));
    if (cache_bit == 1) {
        /* Single-bit control only. It is not a genuine shared-cache image. */
        controlled = malloc(sizeof(source_image));
        EXPECT(controlled);
        memcpy(controlled, source_image, sizeof(source_image));
        controlled[flag_byte] |= 0x80;
        file = controlled;
    }
    EXPECT(mp_image_open(&h.image, file, sizeof(source_image), slide));
    EXPECT(h.image.filetype == MP_IMAGE_EXECUTE && !h.image.dependency_count &&
           !h.image.bind.size &&
           h.image.text_addr == h.image.entry && h.image.text_size >= 4 * FIRST_INSN);
#ifdef MP_SOURCE_CHAIN_PROBE
    EXPECT(h.image.chained.size >= 28 && h.image.exports.size);
#else
    EXPECT(!h.image.chained.size);
#endif
    /* All chosen virtual domains are well outside the bounded __TEXT mapping. */
    EXPECT(h.image.base < STACK_BASE && h.image.text_addr < STACK_BASE &&
           h.image.text_size < STACK_BASE - h.image.text_addr);
#ifdef MP_SOURCE_REBASE_STOP
    if (cache_bit == 0) {
        const uint32_t commands = u32(file + 20);
        EXPECT(h.image.text_addr - h.image.base >= 32 &&
               commands <= h.image.text_addr - h.image.base - 32);
        h.header_bytes = 32 + (size_t)commands;
        h.command_count = u32(file + 16);
        EXPECT(h.command_count && h.command_count <= COMMAND_LIMIT);
        size_t offset = 32;
        for (size_t i = 0; i < h.command_count; ++i) {
            EXPECT(h.header_bytes - offset >= 8);
            h.command_offset[i] = offset;
            if (u32(file + offset) == UINT32_C(0x80000034)) {
                EXPECT(h.chain_index == SIZE_MAX);
                h.chain_index = i;
            }
            const uint32_t size = u32(file + offset + 4);
            EXPECT(size >= 8 && size <= h.header_bytes - offset);
            offset += size;
        }
        EXPECT(offset == h.header_bytes);
#ifdef MP_SOURCE_CHAIN_PROBE
        EXPECT(h.chain_index < h.command_count);
#else
        EXPECT(h.chain_index == SIZE_MAX);
#endif
    }
#else
    EXPECT(!h.image.rebase.size);
#endif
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
        if (deny_flags && stop == MP_CPU_FAULT) {
            EXPECT(h.flags_reads == 1);
            goto stopped;
        }
        EXPECT(stop == MP_CPU_SVC && !(deny_flags && h.flags_reads));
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
        case SOURCE_BLOCK_DISPOSE: /* Public command walk finished. */
            EXPECT(h.header_bytes && cache_bit == 0 && in_stack(c.x[0], 16) &&
                   c.x[1] == 8 && h.command_reads >= h.command_count);
            for (size_t i = 0; i < h.command_count; ++i)
                EXPECT(h.command_seen[i] == (i <= h.chain_index));
#ifdef MP_SOURCE_BLOCKS_STACK
            EXPECT(!h.closure_calls && stack_byref(h.stack, c.x[0], c.x[1]));
            ++h.closure_calls;
            break; /* Resume into the original public runtime using guest data. */
#ifdef MP_SOURCE_CHAIN_PROBE
        case SOURCE_GET_SLIDE: /* Actual chained-command assertion passed. */
            EXPECT(h.header_bytes && cache_bit == 0 && h.closure_calls == 1 &&
                   h.chain_index < h.command_count && c.x[0] == h.image.base);
#else
        case 0x4d60: /* Original assertion rejected an image without fixups. */
            EXPECT(h.header_bytes && cache_bit == 0 && h.closure_calls == 1 &&
                   h.chain_index == SIZE_MAX);
#endif
#endif
            goto stopped;
        case SOURCE_REBASE: /* Actual cache check chose the on-disk path. */
            EXPECT(!h.header_bytes && cache_bit == 0 && c.x[0] == h.image.base);
            goto stopped;
        case SOURCE_STOP:
            EXPECT(cache_bit != 0 && c.x[0] == args.sp && c.x[1] == PREVIOUS_IMAGE &&
                   c.x[2] == CACHE_IMAGE && c.x[3] == supplied_timestamp);
            EXPECT(c.x[4] == (supplied_timestamp ? supplied_timestamp :
                             h.clock.absolute + h.clock.sleep) && c.x[5] == h.image.base);
            goto stopped;
        default:
            EXPECT(0 && "unexpected trace or instruction boundary");
        }
    }
    EXPECT(0 && "ran out of guest events");
stopped:
    EXPECT(h.flags_reads == (cache_bit >= 0 ? 1u : 0u));
    EXPECT(h.nsamples == (supplied_timestamp ? 0u : clock_changes ? 2u : 1u) &&
           h.status_reads == (mode == QUIET ? 1u : 2u) &&
           h.markers == (mode == TRACED ? 1u : 0u) &&
           h.trace.count == h.markers && !h.trace.dropped);
    if (h.markers)
        EXPECT(h.trace.events[0].code == TRACE_ID && h.trace.events[0].ticks == h.clock.absolute);
    pass = 1;
close:
    mp_image_close(&h.image);
    free(controlled);
    return pass;
#undef EXPECT
}

int main(void) {
#ifdef MP_SOURCE_CACHE_PROBE
    const int first = 0, last = 1;
#else
    const int first = -1, last = -1;
#endif
    unsigned cases = 0, refusals = 0;
#ifdef MP_SOURCE_BLOCKS_STACK
    if (!guard_controls()) {
        fputs("FAIL: isolated stack-byref gate\n", stderr);
        return 1;
    }
#endif
    for (unsigned i = 0; i < 2; ++i) {
        const uint64_t slide = i ? UINT64_C(0x22540000) : UINT64_C(0x12600000);
        for (int cache = first; cache <= last; ++cache) {
            if (cache >= 0) {
                if (!check(slide, 0, 0, QUIET, 0, cache, 1)) return 1;
                ++refusals;
            }
            for (unsigned skew = 0; skew <= 8; skew += 8)
                for (int mode = QUIET; mode <= TRACE_THEN_QUIET; ++mode) {
                    if (!check(slide, 0, skew, (trace_mode)mode, 0, cache, 0) ||
                        !check(slide, USER_TICKS, skew, (trace_mode)mode, 0, cache, 0) ||
                        !check(slide, 0, skew, (trace_mode)mode, 1, cache, 0)) return 1;
                    cases += 3;
                }
        }
    }
#ifdef MP_SOURCE_CHAIN_PROBE
    printf("PASS: %u public chained-header assertions passed and stopped at getSlide; "
           "%u cache-flag controls, %u flags-read faults, 6 rejected byref forms. "
           "No chained slot was read or written.\n", cases / 2, cases / 2, refusals);
#elif defined(MP_SOURCE_BLOCKS_STACK)
    printf("PASS: %u real chain-free assertions after public Blocks stack return; "
           "%u cache-flag controls, %u flags-read faults, 6 rejected byref forms. "
           "No fixups or shipping image.\n", cases / 2, cases / 2, refusals);
#elif defined(MP_SOURCE_REBASE_STOP)
    printf("BLOCKED: public rebaseSelf walked every load command; %u Blocks-runtime stops, "
           "%u cache-flag controls and %u refused header reads. No assertion or relocation reached.\n",
           cases / 2, cases / 2, refusals);
#else
    if (refusals)
        printf("PASS: Apple public source cache classification, %u guest stops before "
               "rebase/metrics; %u refused flag reads; no actual shared cache or device\n",
               cases, refusals);
    else
        printf("PASS: Apple public source-prefix startup, %u guest stops before inDyldCache; "
               "no shipping macOS or device execution\n", cases);
#endif
    return 0;
}
