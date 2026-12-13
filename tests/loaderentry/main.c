/* Mapped instruction-entry test for two original fixtures. Not a launcher. */
#include "mp_cpu.h"
#include "mp_image.h"
#include "mp_entry.h"
#include "mp_startup.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STACK_BASE UINT64_C(0x700000000)
#define DYLINKER_SLIDE UINT64_C(0x300000000)
#define STACK_SIZE 8192u
#define FILE_LIMIT (4u * 1024u * 1024u)
#define INSN_BUDGET 1024u

#ifdef MP_TEST_LOADER_TRANSFER
#include "mp_darwin.h"
#endif

typedef struct {
    mp_image app, linker;
    uint8_t stack[STACK_SIZE];
#ifdef MP_TEST_LOADER_TRANSFER
    unsigned entered_app;
#endif
} probe;

static int load_file(const char *path, uint8_t **out, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *bytes = malloc(FILE_LIMIT + 1u);
    if (!bytes) { fclose(f); return 0; }
    size_t count = fread(bytes, 1, FILE_LIMIT + 1u, f);
    int ok = !ferror(f) && feof(f) && count && count <= FILE_LIMIT;
    fclose(f);
    if (!ok) { free(bytes); return 0; }
    *out = bytes;
    *size = count;
    return 1;
}

static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a <= b ? b - a < n : a - b < m);
}

static int disjoint(const probe *p) {
    const mp_image *imgs[] = { &p->app, &p->linker };
    for (size_t k = 0; k < 2; ++k) {
        for (size_t i = 0; i < imgs[k]->segment_count; ++i) {
            const mp_image_segment *a = &imgs[k]->segments[i];
            if (!a->bytes) continue;
            if (overlap(a->vmaddr, a->vmsize, STACK_BASE, STACK_SIZE)) return 0;
            if (k) continue;
            for (size_t j = 0; j < p->linker.segment_count; ++j) {
                const mp_image_segment *b = &p->linker.segments[j];
                if (b->bytes && overlap(a->vmaddr, a->vmsize, b->vmaddr, b->vmsize))
                    return 0;
            }
        }
    }
    return 1;
}

static int fetch(void *opaque, uint64_t addr, uint8_t *out, size_t n) {
    probe *p = opaque;
    if (mp_image_fetch(&p->linker, addr, out, n)) return 1;
#ifdef MP_TEST_LOADER_TRANSFER
    if (!p->entered_app && addr != p->app.entry) return 0;
    if (!mp_image_fetch(&p->app, addr, out, n)) return 0;
    p->entered_app = 1;
    return 1;
#else
    return 0;
#endif
}

static int stack_contains(uint64_t addr, size_t n) {
    return addr >= STACK_BASE && addr - STACK_BASE < STACK_SIZE &&
           n && n <= STACK_SIZE - (size_t)(addr - STACK_BASE);
}

static int read_guest(void *opaque, uint64_t addr, uint8_t *out, size_t n) {
    probe *p = opaque;
    if (stack_contains(addr, n)) {
        memcpy(out, p->stack + (size_t)(addr - STACK_BASE), n);
        return 1;
    }
    return mp_image_read(&p->linker, addr, out, n) ||
           mp_image_read(&p->app, addr, out, n);
}

static int write_guest(void *opaque, uint64_t addr, uint8_t *src, size_t n) {
    probe *p = opaque;
    if (!stack_contains(addr, n)) return 0;
    memcpy(p->stack + (size_t)(addr - STACK_BASE), src, n);
    return 1;
}

#ifdef MP_TEST_LOADER_TRANSFER
static int run_transfer(probe *p, mp_cpu *cpu, uint64_t initial_sp) {
    mp_darwin_guest guest;
    if (!mp_darwin_init(&guest, 73)) return 0;
    unsigned calls = 0;
    for (unsigned i = 0; i < INSN_BUDGET; ++i) {
        const uint64_t instruction_pc = cpu->pc;
        const mp_cpu_stop stop = mp_cpu_run_mapped(cpu, 1, fetch, read_guest,
                                                   write_guest, p);
        if (stop == MP_CPU_LIMIT) continue;
        if (stop == MP_CPU_SVC && p->entered_app &&
            instruction_pc >= p->app.text_addr &&
            instruction_pc - p->app.text_addr < p->app.text_size) {
            mp_darwin_trap trap = {0};
            const mp_darwin_result result =
                mp_darwin_handle(&guest, cpu, stop, fetch, read_guest, p, &trap);
            if (result == MP_DARWIN_INVALID || result == MP_DARWIN_UNSUPPORTED ||
                trap.kind != MP_DARWIN_BSD || trap.pc != instruction_pc ||
                trap.resume_pc != instruction_pc + 4) break;
            if (calls == 0 && trap.number == 4 && result == MP_DARWIN_RESUME &&
                cpu->x[0] == 1 && !(cpu->nzcv & 0x20000000u) &&
                guest.out.size == 1 && guest.out.bytes[0] == '7' && !guest.err.size) {
                ++calls;
                continue;
            }
            if (calls == 1 && trap.number == 1 && result == MP_DARWIN_EXITED &&
                guest.exited && guest.status == 42 && guest.out.size == 1 &&
                guest.out.bytes[0] == '7' && !guest.err.size &&
                cpu->sp == initial_sp)
                return 1;
        }
        fprintf(stderr, "loader transfer: stop=%d at 0x%llx, checked calls=%u\n",
                (int)stop, (unsigned long long)instruction_pc, calls);
        return 0;
    }
    fprintf(stderr, "loader transfer: instruction budget exhausted or unexpected trap, calls=%u\n",
            calls);
    return 0;
}
#endif

enum { VALID_FRAME, BAD_HEADER, BAD_ENV_TERMINATOR };

static int check_entry(probe *p, int mode) {
    const char *const argv[] = {"mp-probe", "7", NULL};
    const char *const envp[] = {"MACPAD_PROBE=1", NULL};
    const char *const apple[] = {"executable_path=/mp-probe", NULL};
    mp_startup_t startup;
    if (!mp_startup_build(p->stack, sizeof p->stack, STACK_BASE,
                          p->app.base, argv, envp, apple, &startup))
        return 0;
    if (!stack_contains(startup.sp, 72) || startup.sp % 16 != 0 ||
        startup.argc != 2 || startup.argv != startup.sp + 16 ||
        startup.envp != startup.sp + 40 || startup.apple != startup.sp + 56)
        return 0;
    if (mode == VALID_FRAME) {
        mp_entry_t decoded;
        if (!mp_entry_decode(p->stack, sizeof p->stack, STACK_BASE,
                             startup.sp, p->app.base, &decoded) ||
            decoded.args.sp != startup.sp || decoded.args.argc != startup.argc ||
            decoded.args.argv != startup.argv || decoded.args.envp != startup.envp ||
            decoded.args.apple != startup.apple || decoded.envc != 1 ||
            decoded.applec != 1) {
            fputs("loader fixture: host startup records disagree\n", stderr);
            return 0;
        }
    }
    uint8_t *frame = p->stack + (size_t)(startup.sp - STACK_BASE);
    if (mode == BAD_HEADER) {
        /* Nonzero, aligned, unmapped guest address. */
        memset(frame, 0xff, 8);
        frame[0] = 0xf8;
    } else if (mode == BAD_ENV_TERMINATOR) {
        /* Replace envp[1]'s NULL with envp[0]'s valid string address. */
        memcpy(frame + 48, frame + 40, 8);
    }
    mp_cpu cpu = { .pc = p->linker.entry, .sp = startup.sp };
    for (size_t i = 0; i < 4; ++i) cpu.x[i] = UINT64_C(0xa5a5000000000000) + i;
#ifdef MP_TEST_LOADER_TRANSFER
    p->entered_app = 0;
    if (mode == VALID_FRAME) return run_transfer(p, &cpu, startup.sp);
#endif
    const mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, INSN_BUDGET, fetch, read_guest,
                                               write_guest, p);
    const int rejected = stop == MP_CPU_EXIT && cpu.x[0] == 64;
    const int ok = mode == VALID_FRAME ?
        stop == MP_CPU_EXIT && cpu.x[0] == 42 && cpu.sp == startup.sp :
        rejected || (mode == BAD_HEADER && stop == MP_CPU_FAULT &&
                     cpu.pc >= p->linker.text_addr &&
                     cpu.pc - p->linker.text_addr < p->linker.text_size);
    if (!ok)
        fprintf(stderr, "loader fixture (case=%d): stop=%d pc=0x%llx result=%llu\n",
                mode, (int)stop, (unsigned long long)cpu.pc,
                (unsigned long long)cpu.x[0]);
    return ok;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fputs("usage: test-loader-entry <original app> <original linker>\n", stderr);
        return 2;
    }
    probe p = {0};
    uint8_t *app = NULL, *linker = NULL, word[4];
    size_t a_len = 0, l_len = 0;
    int ok = load_file(argv[1], &app, &a_len) && load_file(argv[2], &linker, &l_len) &&
             mp_image_open(&p.app, app, a_len, 0) &&
             mp_image_open(&p.linker, linker, l_len, DYLINKER_SLIDE) &&
             p.app.filetype == MP_IMAGE_EXECUTE && p.linker.filetype == MP_IMAGE_DYLINKER &&
             strcmp(p.app.interpreter, p.linker.install_name) == 0 &&
             p.linker.entry != p.app.entry && disjoint(&p);
    if (!ok) fputs("loader fixture: could not open independent app/linker maps\n", stderr);
    if (ok) {
        mp_image_seal(&p.app);
        mp_image_seal(&p.linker);
        ok = mp_image_fetch(&p.linker, p.linker.entry, word, sizeof word) &&
             check_entry(&p, VALID_FRAME) && check_entry(&p, BAD_HEADER) &&
             check_entry(&p, BAD_ENV_TERMINATOR);
    }
    mp_image_close(&p.linker);
    mp_image_close(&p.app);
    free(linker);
    free(app);
    if (!ok) return 1;
#ifdef MP_TEST_LOADER_TRANSFER
    puts("PASS: original mapped loader transferred into LC_MAIN and the guest produced one byte and exited");
#else
    puts("PASS: mapped original MH_DYLINKER used its entry and read its own stack; invalid frames rejected");
#endif
    return 0;
}
