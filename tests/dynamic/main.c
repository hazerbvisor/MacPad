/* End-to-end check for the original toolchain-linked probe, not a macOS launcher. */
#include "mp_cpu.h"
#include "mp_guestargs.h"
#include "mp_image.h"
#include "mp_link.h"
#include "mp_startup.h"
#if defined(MP_LINKED_REPLAY) && defined(MP_LINKED_NATIVE)
#error choose one linked probe backend
#endif
#ifdef MP_LINKED_NATIVE
#include "mp_native.h"
#endif
#ifdef MP_LINKED_REPLAY
#include "mp_replay.h"
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STACK_BASE UINT64_C(0x700000000)
#define DYLIB_SLIDE UINT64_C(0x200000000)
#define STACK_SIZE 8192u
#define FILE_LIMIT (4u * 1024u * 1024u)
#define INSTALL_NAME "@executable_path/libMacPadProbe.dylib"
#define INSN_BUDGET 1024u
#define TRACE_LIMIT 1024u
#define LOADER_CAP 512u
#define LOADER_ROM_SIZE 4096u
#define LOADER_ROM MP_GUESTARGS_DESCRIPTOR
#define HANDOFF_BUDGET 160u

typedef struct {
    mp_image app, dylib;
    uint8_t stack[STACK_SIZE], loader[LOADER_CAP], descriptor[32];
    size_t loader_size;
    int handoff;
    FILE *trace;
    size_t traced;
    int trace_failed;
#ifdef MP_LINKED_REPLAY
    mp_replay_stats replay;
#endif
#ifdef MP_LINKED_NATIVE
    mp_native *native;
#endif
#if defined(MP_LINKED_REPLAY) || defined(MP_LINKED_NATIVE)
    size_t backend_calls, declined;
    int compare_failed;
#endif
} run_context;

static int load_file(const char *path, uint8_t **out, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *bytes = malloc(FILE_LIMIT + 1u);
    if (!bytes) { fclose(f); return 0; }
    const size_t count = fread(bytes, 1, FILE_LIMIT + 1u, f);
    const int ok = !ferror(f) && feof(f) && count > 0 && count <= FILE_LIMIT;
    fclose(f);
    if (!ok) { free(bytes); return 0; }
    *out = bytes;
    *n = count;
    return 1;
}

static int stack_bounds(uint64_t address, size_t n) {
    return address >= STACK_BASE && address - STACK_BASE < STACK_SIZE &&
           n > 0 && n <= STACK_SIZE - (size_t)(address - STACK_BASE);
}

static int segment_contains(const mp_image_segment *a, uint64_t address) {
    return a->bytes && address >= a->vmaddr && address - a->vmaddr < a->vmsize;
}

static mp_image *image_at(run_context *ctx, uint64_t address) {
    for (size_t i = 0; i < ctx->app.segment_count; ++i)
        if (segment_contains(&ctx->app.segments[i], address)) return &ctx->app;
    for (size_t i = 0; i < ctx->dylib.segment_count; ++i)
        if (segment_contains(&ctx->dylib.segments[i], address)) return &ctx->dylib;
    return NULL;
}

static int fetch_guest(void *opaque, uint64_t address, uint8_t *buf, size_t n) {
    run_context *ctx = opaque;
    if (address >= MP_GUESTARGS_ENTRY && address - MP_GUESTARGS_ENTRY < ctx->loader_size) {
        const size_t offset = (size_t)(address - MP_GUESTARGS_ENTRY);
        if (!n || n > ctx->loader_size - offset) return 0;
        memcpy(buf, ctx->loader + offset, n);
        return 1;
    }
    mp_image *im = image_at(ctx, address);
    return im && mp_image_fetch(im, address, buf, n);
}

static int read_guest(void *opaque, uint64_t address, uint8_t *buf, size_t n) {
    run_context *ctx = opaque;
    mp_image *im = image_at(ctx, address);
    if (im) return mp_image_read(im, address, buf, n);
    if (ctx->handoff && address >= LOADER_ROM && address - LOADER_ROM < sizeof ctx->descriptor) {
        const size_t offset = (size_t)(address - LOADER_ROM);
        if (!n || n > sizeof ctx->descriptor - offset) return 0;
        memcpy(buf, ctx->descriptor + offset, n);
        return 1;
    }
    if (!stack_bounds(address, n)) return 0;
    memcpy(buf, ctx->stack + (size_t)(address - STACK_BASE), n);
    return 1;
}

static int write_guest(void *opaque, uint64_t address, uint8_t *buf, size_t n) {
    run_context *ctx = opaque;
    mp_image *im = image_at(ctx, address);
    if (im) return mp_image_write(im, address, buf, n);
    if (!stack_bounds(address, n)) return 0;
    memcpy(ctx->stack + (size_t)(address - STACK_BASE), buf, n);
    return 1;
}

static int map_disjoint(const run_context *ctx) {
    const mp_image *images[] = {&ctx->app, &ctx->dylib};
    for (size_t k = 0; k < 2; ++k) {
        for (size_t i = 0; i < images[k]->segment_count; ++i) {
            const mp_image_segment *a = &images[k]->segments[i];
            if (!a->bytes || a->vmsize == 0) continue;
            if (a->vmaddr > UINT64_MAX - a->vmsize) return 0;
            const uint64_t end = a->vmaddr + a->vmsize;
            if ((a->vmaddr < STACK_BASE + STACK_SIZE && STACK_BASE < end) ||
                (a->vmaddr < LOADER_ROM + LOADER_ROM_SIZE && LOADER_ROM < end))
                return 0;
            if (k != 0) continue;
            for (size_t j = 0; j < ctx->dylib.segment_count; ++j) {
                const mp_image_segment *b = &ctx->dylib.segments[j];
                if (b->bytes && b->vmsize &&
                    (b->vmaddr > UINT64_MAX - b->vmsize ||
                    (a->vmaddr < b->vmaddr + b->vmsize && b->vmaddr < end))) return 0;
            }
        }
    }
    return 1;
}

static void store_le64(uint8_t v[8], uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) v[i] = (uint8_t)(value >> (8 * i));
}

static uint64_t load_le64(const uint8_t v[8]) {
    uint64_t n = 0;
    for (unsigned i = 0; i < 8; ++i) n |= (uint64_t)v[i] << (8u * i);
    return n;
}

static int capture_block(void *opaque, mp_cpu *unused, const uint8_t *text, size_t length) {
    run_context *ctx = opaque;
    (void)unused;
    if (ctx->trace_failed || ctx->traced == TRACE_LIMIT || length < 4 ||
        length > 256 || length % 4) {
        ctx->trace_failed = 1;
        return 0;
    }
    static const char hex[] = "0123456789abcdef";
    char line[513];
    for (size_t i = 0; i < length; ++i) {
        line[2 * i] = hex[text[i] >> 4];
        line[2 * i + 1] = hex[text[i] & 15];
    }
    line[2 * length] = '\n';
    if (fwrite(line, 1, 2 * length + 1, ctx->trace) != 2 * length + 1)
        ctx->trace_failed = 1;
    else
        ++ctx->traced;
    return 0; /* Capture uses the reference interpreter for every block. */
}

#if defined(MP_LINKED_REPLAY) || defined(MP_LINKED_NATIVE)
static int compare_backend(void *opaque, mp_cpu *cpu, const uint8_t *text, size_t length) {
    run_context *ctx = opaque;
    mp_cpu interpreted = *cpu, compiled = *cpu;
    ++ctx->backend_calls;
#ifdef MP_LINKED_NATIVE
    const int executed = mp_native_backend(ctx->native, &compiled, text, length);
#else
    const int executed = mp_replay_backend(&ctx->replay, &compiled, text, length);
#endif
    if (executed != 1) { ++ctx->declined; return 0; }
    if (mp_cpu_run(&interpreted, text, length, cpu->pc, length / 4) != MP_CPU_LIMIT ||
        memcmp(compiled.x, interpreted.x, sizeof compiled.x) != 0 ||
        compiled.sp != interpreted.sp || compiled.pc != cpu->pc ||
        compiled.nzcv != interpreted.nzcv || compiled.tpidr_el0 != interpreted.tpidr_el0) {
        fprintf(stderr, "translated block differs at guest 0x%llx (%zu bytes)\n",
                (unsigned long long)cpu->pc, length);
        ctx->compare_failed = 1;
        return 0;
    }
    memcpy(cpu->x, compiled.x, sizeof cpu->x);
    cpu->sp = compiled.sp;
    return 1;
}
#endif

static int execute(run_context *ctx, mp_cpu *state, const char *stage) {
    mp_cpu_backend backend = ctx->trace ? capture_block : NULL;
#if defined(MP_LINKED_REPLAY) || defined(MP_LINKED_NATIVE)
    if (!backend) backend = compare_backend;
#endif
    const size_t budget = state->pc == MP_GUESTARGS_ENTRY
        ? (ctx->handoff ? HANDOFF_BUDGET : MP_GUESTARGS_BUDGET) : INSN_BUDGET;
    const mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(
        state, budget, fetch_guest, read_guest, write_guest, ctx, backend, ctx);
    if (ctx->trace_failed) return 0;
#if defined(MP_LINKED_REPLAY) || defined(MP_LINKED_NATIVE)
    if (ctx->compare_failed) return 0;
#endif
    if (stop == MP_CPU_EXIT) return 1;
    fprintf(stderr, "%s stopped (%d) at 0x%llx\n", stage, (int)stop,
            (unsigned long long)state->pc);
    return 0;
}

static int expect_exit_at(run_context *ctx, mp_cpu state, const char *stage,
                          uint64_t expected, mp_image *owner) {
    const uint64_t sp = state.sp;
    if (!execute(ctx, &state, stage)) return 0;
    uint8_t word[4];
    const int owner_ok = !owner ||
        (image_at(ctx, state.pc) == owner && mp_image_fetch(owner, state.pc, word, sizeof word));
    if (state.x[0] == expected && state.sp == sp && state.x[30] == 0 && owner_ok) return 1;
    fprintf(stderr, "%s: expected %llu, got %llu; stack/return restored: %s; exit image correct: %s\n",
            stage, (unsigned long long)expected, (unsigned long long)state.x[0],
            (state.sp == sp && state.x[30] == 0) ? "yes" : "no", owner_ok ? "yes" : "no");
    return 0;
}

static int expect_exit(run_context *ctx, mp_cpu state, const char *stage, uint64_t expected) {
    return expect_exit_at(ctx, state, stage, expected, NULL);
}

static int test_pair(run_context *ctx) {
    char error[512] = {0};
    if (ctx->app.dependency_count != 1 || strcmp(ctx->app.dependencies[0], INSTALL_NAME) ||
        strcmp(ctx->dylib.install_name, INSTALL_NAME) || !map_disjoint(ctx)) {
        fputs("unexpected probe dependency or overlapping guest mappings\n", stderr);
        return 0;
    }
    const char *const argv[] = {"mp-probe", "7", NULL};
    mp_startup_t startup;
    if (!mp_startup_build(ctx->stack, sizeof ctx->stack, STACK_BASE, ctx->app.base,
                          argv, NULL, NULL, &startup)) {
        fputs("failed to prepare the guest argument stack\n", stderr);
        return 0;
    }
    /* Original synthetic first-entry probe, never Apple's dyld. It sees
       the Mach header and argv vectors from SP alone, before fixups/init. */
    ctx->loader_size = mp_guestargs_text(ctx->loader, sizeof ctx->loader);
    if (!ctx->loader_size || ctx->app.base != MP_GUESTARGS_HEADER) return 0;
    const mp_cpu first = {.x = {UINT64_MAX, 0x111, 0x222, 0x333},
                          .pc = MP_GUESTARGS_ENTRY, .sp = startup.sp};
    uint8_t wrong_argc_byte = 3;
    uint8_t right_argc_byte = 2;
    if (write_guest(ctx, first.pc, &wrong_argc_byte, 1) ||
        !expect_exit(ctx, first, "synthetic loader entry from SP", MP_GUESTARGS_OK) ||
        !write_guest(ctx, startup.sp + 8, &wrong_argc_byte, 1) ||
        !expect_exit(ctx, first, "synthetic loader with invalid argc", MP_GUESTARGS_BAD) ||
        !write_guest(ctx, startup.sp + 8, &right_argc_byte, 1))
        return 0;

    if (mp_link_pair(&ctx->app, NULL, error, sizeof error) || !strstr(error, INSTALL_NAME)) {
        fputs("missing probe dylib was not reported by its install name\n", stderr);
        return 0;
    }
    if (!mp_link_pair(&ctx->app, &ctx->dylib, error, sizeof error)) {
        fprintf(stderr, "probe link: %s\n", error);
        return 0;
    }
    if (mp_link_pair(&ctx->app, &ctx->dylib, error, sizeof error)) {
        fputs("probe pair unexpectedly accepted a second link\n", stderr);
        return 0;
    }
    mp_image_seal(&ctx->app);
    mp_image_seal(&ctx->dylib);

    uint8_t ptr[8] = {0};
    const size_t init_width = ctx->dylib.init_is_offset ? 4 : 8;
    if (ctx->dylib.init_count != 1 || !ctx->dylib.init_addr ||
        !mp_image_read(&ctx->dylib, ctx->dylib.init_addr, ptr, init_width)) {
        fputs("expected exactly one mapped dylib initializer\n", stderr);
        return 0;
    }
    uint64_t ctor_addr = load_le64(ptr);
    if (ctx->dylib.init_is_offset) {
        if (ctor_addr > UINT64_MAX - ctx->dylib.base) return 0;
        ctor_addr += ctx->dylib.base;
    }
    const mp_cpu initial_ctor = {.pc = ctor_addr, .sp = startup.sp};
    const mp_cpu initial_main = {
        .x = {startup.argc, startup.argv, startup.envp, startup.apple},
        .pc = ctx->app.entry, .sp = startup.sp
    };
    if (!initial_ctor.pc || image_at(ctx, initial_ctor.pc) != &ctx->dylib) return 0;
    if (mp_image_write(&ctx->dylib, ctx->dylib.init_addr, ptr, init_width) ||
        fetch_guest(ctx, startup.sp, ptr, 4)) {
        fputs("read-only initializer or non-executable stack protection missing\n", stderr);
        return 0;
    }
    /* The positive path re-enters the original first-loader stub with the
       same poisoned registers. Guest code reads its descriptor, calls its
       constructor, derives arguments from SP, then tail-branches to LC_MAIN. */
    uint8_t entry_word[4];
    if (((initial_ctor.pc | initial_main.pc) & 3u) ||
        !mp_image_fetch(&ctx->dylib, initial_ctor.pc, entry_word, sizeof entry_word) ||
        !mp_image_fetch(&ctx->app, initial_main.pc, entry_word, sizeof entry_word) ||
        !expect_exit(ctx, initial_main, "probe without constructor", 65))
        return 0;
    store_le64(ctx->descriptor, 1);
    store_le64(ctx->descriptor + 8, ctx->app.base);
    store_le64(ctx->descriptor + 16, initial_ctor.pc);
    store_le64(ctx->descriptor + 24, initial_main.pc);
    ctx->loader_size = mp_guestargs_handoff_text(ctx->loader, sizeof ctx->loader);
    ctx->handoff = 1;
    if (!ctx->loader_size || write_guest(ctx, LOADER_ROM, entry_word, sizeof entry_word) ||
        fetch_guest(ctx, LOADER_ROM, entry_word, sizeof entry_word))
        return 0;
    store_le64(ctx->descriptor, 2);
    if (!expect_exit(ctx, first, "synthetic loader refuses wrong descriptor version", MP_GUESTARGS_BAD))
        return 0;
    store_le64(ctx->descriptor, 1);
    store_le64(ctx->descriptor + 8, ctx->app.base + 8);
    if (!expect_exit(ctx, first, "synthetic loader refuses wrong descriptor header", MP_GUESTARGS_BAD))
        return 0;
    store_le64(ctx->descriptor + 8, ctx->app.base);
    store_le64(ctx->descriptor + 16, 0);
    if (!expect_exit(ctx, first, "synthetic loader refuses missing initializer", MP_GUESTARGS_BAD))
        return 0;
    store_le64(ctx->descriptor + 16, initial_ctor.pc);
    store_le64(ctx->descriptor + 24, 0);
    if (!expect_exit(ctx, first, "synthetic loader refuses missing app entry", MP_GUESTARGS_BAD))
        return 0;
    store_le64(ctx->descriptor + 24, initial_main.pc);
    if (!expect_exit_at(ctx, first, "synthetic loader calls constructor and hands off", 42, &ctx->app))
        return 0;
    mp_cpu wrong_argc = initial_main;
    wrong_argc.x[0] = 1;
    if (!expect_exit(ctx, wrong_argc, "probe wrong argc", 64) ||
        !read_guest(ctx, startup.argv + 8, ptr, sizeof ptr)) return 0;
    const uint64_t second_arg = load_le64(ptr);
    uint8_t digit = '8';
    if (!write_guest(ctx, second_arg, &digit, 1) ||
        !expect_exit(ctx, initial_main, "probe wrong argv", 64)) return 0;
    digit = '7';
    if (!write_guest(ctx, second_arg, &digit, 1) ||
        !expect_exit(ctx, initial_ctor, "probe repeated constructor", 0) ||
        !expect_exit(ctx, initial_main, "probe after repeated constructor", 65)) return 0;
    return 1;
}

int main(int argc, char **argv) {
    int app_arg = 1;
    const int expect_chained = argc > app_arg && strcmp(argv[app_arg], "--expect-chained") == 0;
    if (expect_chained) ++app_arg;
    const char *capture_path = NULL;
#if !defined(MP_LINKED_REPLAY) && !defined(MP_LINKED_NATIVE)
    if (argc - app_arg == 4 && strcmp(argv[app_arg], "--capture") == 0) {
        capture_path = argv[app_arg + 1];
        app_arg += 2;
    }
#endif
    if (argc - app_arg != 2) {
        fputs("usage: linked probe [--expect-chained] [--capture BLOCKS_HEX] MP_PROBE LIBMACPADPROBE\n",
              stderr);
        return 2;
    }
    const int capture = capture_path != NULL;
    run_context *ctx = calloc(1, sizeof *ctx);
    uint8_t *a = NULL, *b = NULL;
    size_t an = 0, bn = 0;
    int result = 1;
    if (ctx && capture) ctx->trace = fopen(capture_path, "wb");
#ifdef MP_LINKED_NATIVE
    if (ctx && !capture) {
        ctx->native = mp_native_create();
        if (!ctx->native) {
            fprintf(stderr, "linked native JIT unavailable: %s (no live JIT proof)\n",
                    mp_native_unavailable_reason());
            free(ctx);
            return 77;
        }
    }
#endif
    if (ctx && capture && !ctx->trace) {
        fputs("unable to write arithmetic block capture\n", stderr);
    } else if (!ctx || !load_file(argv[app_arg], &a, &an)) {
        fputs("unable to read the locally linked probe executable (4 MiB file cap)\n", stderr);
    } else if (!load_file(argv[app_arg + 1], &b, &bn)) {
        fprintf(stderr, "unable to read fixture dependency %s (4 MiB file cap)\n", INSTALL_NAME);
    } else if (!mp_image_open(&ctx->app, a, an, 0) ||
               !mp_image_open(&ctx->dylib, b, bn, DYLIB_SLIDE)) {
        fputs("failed to parse the locally linked probe pair\n", stderr);
    } else if (!!ctx->app.chained.size != !!ctx->dylib.chained.size ||
               (expect_chained && !ctx->app.chained.size)) {
        fputs("probe pair did not use the requested matching chained fixup format\n", stderr);
    } else if (test_pair(ctx)) {
        if (ctx->app.chained.size)
            puts("PASS: linked ARM64 probe used modern chained fixups");
        puts("PASS: linked ARM64 probe read argv, resolved an import, and returned 42 only with one initializer run");
        puts("PASS: synthetic loader validated SP, called the initializer and entered the app under guest control");
        puts("PASS: missing dylib reported by install name");
        result = 0;
        if (capture && !ctx->traced) result = 1;
#ifdef MP_LINKED_REPLAY
        if (!capture) {
            if (!ctx->replay.accepted || ctx->replay.declined || ctx->compare_failed) {
                fprintf(stderr, "translated replay incomplete: accepted=%zu declined=%zu\n",
                        ctx->replay.accepted, ctx->replay.declined);
                result = 1;
            } else {
                printf("PASS: %zu translated blocks agreed with the interpreter in the linked guest (offline, not live JIT)\n",
                       ctx->replay.accepted);
            }
        }
#endif
    }
#ifdef MP_LINKED_NATIVE
    if (ctx && ctx->native) {
        const uint64_t native = mp_native_run_count(ctx->native);
        const uint64_t hits = mp_native_hit_count(ctx->native);
        const uint64_t misses = mp_native_miss_count(ctx->native);
        const uint64_t rejected = mp_native_reject_count(ctx->native);
        if (!result && !ctx->compare_failed && !ctx->declined &&
            native > 0 && native == ctx->backend_calls && hits <= native &&
            misses == native - hits && !rejected) {
            printf("PASS: %llu live JIT blocks matched the interpreter in the linked guest (macOS host only)\n",
                   (unsigned long long)native);
            printf("native slot counts: warm=%llu cold=%llu rejected=%llu\n",
                   (unsigned long long)hits, (unsigned long long)misses,
                   (unsigned long long)rejected);
        } else {
            fprintf(stderr, "linked native JIT did not pass: calls=%zu declined=%zu native=%llu\n",
                    ctx->backend_calls, ctx->declined, (unsigned long long)native);
            result = 1;
        }
        mp_native_destroy(ctx->native);
    }
#endif
    if (ctx) {
        if (ctx->trace && fclose(ctx->trace) != 0) result = 1;
        if (capture && !result) printf("Captured %zu arithmetic blocks\n", ctx->traced);
        mp_image_close(&ctx->dylib);
        mp_image_close(&ctx->app);
    }
    free(ctx);
    free(a);
    free(b);
    return result;
}
