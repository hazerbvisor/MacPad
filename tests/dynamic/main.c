/* End-to-end check for the original toolchain-linked probe, not a macOS launcher. */
#include "mp_cpu.h"
#include "mp_image.h"
#include "mp_link.h"
#include "mp_startup.h"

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

typedef struct {
    mp_image app, dylib;
    uint8_t stack[STACK_SIZE];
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
    mp_image *im = image_at(opaque, address);
    return im && mp_image_fetch(im, address, buf, n);
}

static int read_guest(void *opaque, uint64_t address, uint8_t *buf, size_t n) {
    run_context *ctx = opaque;
    mp_image *im = image_at(ctx, address);
    if (im) return mp_image_read(im, address, buf, n);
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
            if (a->vmaddr < STACK_BASE + STACK_SIZE && STACK_BASE < end) return 0;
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

static uint64_t load_le64(const uint8_t v[8]) {
    uint64_t n = 0;
    for (unsigned i = 0; i < 8; ++i) n |= (uint64_t)v[i] << (8u * i);
    return n;
}

static int execute(run_context *ctx, mp_cpu *state, const char *stage) {
    const mp_cpu_stop stop = mp_cpu_run_mapped(state, INSN_BUDGET,
                                              fetch_guest, read_guest, write_guest, ctx);
    if (stop == MP_CPU_EXIT) return 1;
    fprintf(stderr, "%s stopped (%d) at 0x%llx\n", stage, (int)stop,
            (unsigned long long)state->pc);
    return 0;
}

static int expect_exit(run_context *ctx, mp_cpu state, const char *stage, uint64_t expected) {
    const uint64_t sp = state.sp;
    if (!execute(ctx, &state, stage)) return 0;
    if (state.x[0] == expected && state.sp == sp && state.x[30] == 0) return 1;
    fprintf(stderr, "%s: expected %llu, got %llu; stack/return restored: %s\n",
            stage, (unsigned long long)expected, (unsigned long long)state.x[0],
            (state.sp == sp && state.x[30] == 0) ? "yes" : "no");
    return 0;
}

static int test_pair(run_context *ctx) {
    char error[512] = {0};
    if (ctx->app.dependency_count != 1 || strcmp(ctx->app.dependencies[0], INSTALL_NAME) ||
        strcmp(ctx->dylib.install_name, INSTALL_NAME) || !map_disjoint(ctx)) {
        fputs("unexpected probe dependency or overlapping guest mappings\n", stderr);
        return 0;
    }
    if (mp_link_pair(&ctx->app, NULL, error, sizeof error) || !strstr(error, INSTALL_NAME)) {
        fputs("missing probe dylib was not reported by its install name\n", stderr);
        return 0;
    }
    if (!mp_link_pair(&ctx->app, &ctx->dylib, error, sizeof error)) {
        fprintf(stderr, "probe link: %s\n", error);
        return 0;
    }
    mp_image_seal(&ctx->app);
    mp_image_seal(&ctx->dylib);
    const char *const argv[] = {"mp-probe", "7", NULL};
    mp_startup_t startup;
    if (!mp_startup_build(ctx->stack, sizeof ctx->stack, STACK_BASE, ctx->app.base,
                          argv, NULL, NULL, &startup)) {
        fputs("failed to prepare the guest argument stack\n", stderr);
        return 0;
    }

    uint8_t ptr[8];
    if (ctx->dylib.init_count != 1 || !ctx->dylib.init_addr ||
        !mp_image_read(&ctx->dylib, ctx->dylib.init_addr, ptr, sizeof ptr)) {
        fputs("expected exactly one mapped dylib initializer\n", stderr);
        return 0;
    }
    const mp_cpu initial_ctor = {.pc = load_le64(ptr), .sp = startup.sp};
    const mp_cpu initial_main = {
        .x = {startup.argc, startup.argv, startup.envp, startup.apple},
        .pc = ctx->app.entry, .sp = startup.sp
    };
    if (!initial_ctor.pc || image_at(ctx, initial_ctor.pc) != &ctx->dylib) return 0;
    if (mp_image_write(&ctx->dylib, ctx->dylib.init_addr, ptr, sizeof ptr) ||
        fetch_guest(ctx, startup.sp, ptr, 4)) {
        fputs("read-only initializer or non-executable stack protection missing\n", stderr);
        return 0;
    }
    /* The original probe distinguishes zero, one and repeated
       initialization, and checks the actual argument bytes. */
    if (!expect_exit(ctx, initial_main, "probe without constructor", 65) ||
        !expect_exit(ctx, initial_ctor, "probe constructor", 0) ||
        !expect_exit(ctx, initial_main, "probe entry", 42)) return 0;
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
    if (argc != 3) {
        fputs("usage: test-linked PATH_TO_MP_PROBE PATH_TO_LIBMACPADPROBE\n", stderr);
        return 2;
    }
    run_context *ctx = calloc(1, sizeof *ctx);
    uint8_t *a = NULL, *b = NULL;
    size_t an = 0, bn = 0;
    int result = 1;
    if (!ctx || !load_file(argv[1], &a, &an)) {
        fputs("unable to read the locally linked probe executable (4 MiB file cap)\n", stderr);
    } else if (!load_file(argv[2], &b, &bn)) {
        fprintf(stderr, "unable to read fixture dependency %s (4 MiB file cap)\n", INSTALL_NAME);
    } else if (!mp_image_open(&ctx->app, a, an, 0) ||
               !mp_image_open(&ctx->dylib, b, bn, DYLIB_SLIDE)) {
        fputs("failed to parse the locally linked probe pair\n", stderr);
    } else if (test_pair(ctx)) {
        puts("PASS: linked ARM64 probe read argv, resolved an import, and returned 42 only with one initializer run");
        puts("PASS: missing dylib reported by install name");
        result = 0;
    }
    if (ctx) { mp_image_close(&ctx->dylib); mp_image_close(&ctx->app); }
    free(ctx);
    free(a);
    free(b);
    return result;
}
