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
#include "mp_bootsvc.h"
#include "mp_clockpage.h"
#include "mp_darwin.h"
#define CLOCK_SIZE UINT64_C(0x4000)
typedef enum { CLOCK_OFF, CLOCK_READY, CLOCK_SAMPLED, CLOCK_TRACED } clock_phase;
#endif

typedef struct {
    mp_image app, linker;
    uint8_t stack[STACK_SIZE];
#ifdef MP_TEST_LOADER_TRANSFER
    unsigned entered_app;
    const char *access_fault;
    clock_phase phase;
    unsigned trace_reads;
    mp_clockpage_t page;
    mp_bootsvc_t trace;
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
#ifdef MP_TEST_LOADER_TRANSFER
            if (p->phase != CLOCK_OFF &&
                overlap(a->vmaddr, a->vmsize, MP_CLOCKPAGE_BASE, CLOCK_SIZE)) return 0;
#endif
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
    if (!p->entered_app && addr == p->app.entry &&
        p->phase != CLOCK_OFF && p->phase != CLOCK_TRACED) {
        p->access_fault = "missing-loader-trace";
        return 0;
    }
    if ((!p->entered_app && addr != p->app.entry) ||
        !mp_image_fetch(&p->app, addr, out, n)) {
        p->access_fault = "fetch-fault";
        return 0;
    }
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
#ifdef MP_TEST_LOADER_TRANSFER
    if (p->phase != CLOCK_OFF && overlap(addr, n, MP_CLOCKPAGE_BASE, CLOCK_SIZE)) {
        if (!p->entered_app && p->phase != CLOCK_TRACED &&
            mp_clockpage_read_traced(&p->page, addr, out, n)) {
            if (addr == MP_CLOCKPAGE_BASE + 0x100) ++p->trace_reads;
            return 1;
        }
        p->access_fault = "read-fault";
        return 0;
    }
#endif
    if (stack_contains(addr, n)) {
        memcpy(out, p->stack + (size_t)(addr - STACK_BASE), n);
        return 1;
    }
    if (mp_image_read(&p->linker, addr, out, n) ||
        mp_image_read(&p->app, addr, out, n)) return 1;
#ifdef MP_TEST_LOADER_TRANSFER
    p->access_fault = "read-fault";
#endif
    return 0;
}

static int write_guest(void *opaque, uint64_t addr, uint8_t *src, size_t n) {
    probe *p = opaque;
    if (!stack_contains(addr, n)) {
#ifdef MP_TEST_LOADER_TRANSFER
        p->access_fault = "write-fault";
#endif
        return 0;
    }
    memcpy(p->stack + (size_t)(addr - STACK_BASE), src, n);
    return 1;
}

/* Restrict diagnostics to fixed labels and offsets in validated text. */
static int in_text(const mp_image *image, uint64_t pc) {
    return pc >= image->base && pc >= image->text_addr &&
           pc - image->text_addr < image->text_size;
}

static void print_where(const probe *p, uint64_t pc) {
    if (in_text(&p->linker, pc))
        fprintf(stderr, "loader+0x%llx", (unsigned long long)(pc - p->linker.base));
    else if (in_text(&p->app, pc))
        fprintf(stderr, "app+0x%llx", (unsigned long long)(pc - p->app.base));
    else
        fputs("outside", stderr);
}

#ifdef MP_TEST_LOADER_TRANSFER
static int failed(const probe *p, uint64_t pc, const char *reason, unsigned calls) {
    fprintf(stderr, "loader transfer: %s at ", reason);
    print_where(p, pc);
    fprintf(stderr, ", checked calls=%u\n", calls);
    return 0;
}

static const char *unsupported_service(mp_darwin_kind kind) {
    switch (kind) {
    case MP_DARWIN_BSD: return "unsupported-bsd";
    case MP_DARWIN_INDIRECT: return "unsupported-indirect";
    case MP_DARWIN_MACH: return "unsupported-mach";
    case MP_DARWIN_PLATFORM: return "unsupported-platform";
    }
    return "unsupported-service";
}

/* Select at most one handler for this retired loader trap. Neither handler
 * can write to guest memory here. A rejected request never reaches the app
 * ABI, and entering app text permanently closes this loader-only route. */
static const char *loader_service(probe *p, mp_cpu *cpu, uint64_t pc) {
    mp_darwin_trap trap = {0};
    mp_darwin_result result;
    if (!in_text(&p->linker, pc) || p->entered_app) return "invalid-trap";
    if (p->phase == CLOCK_READY && cpu->x[16] == MP_CLOCKPAGE_ABSTIME) {
        result = mp_clockpage_handle(&p->page, cpu, MP_CPU_SVC, fetch, p, &trap);
    } else if (p->phase == CLOCK_SAMPLED && cpu->x[16] == 179) {
        /* X19 is a private observation point of this test, not a syscall argument. */
        if (cpu->x[19] != p->page.absolute + p->page.sleep) return "clock-mismatch";
        if (p->trace_reads != 2 || cpu->x[0] != UINT32_C(0x1f070034) ||
            cpu->x[1] || cpu->x[2] || cpu->x[3] || cpu->x[4])
            return "trace-mismatch";
        result = mp_bootsvc_handle(&p->trace, cpu, MP_CPU_SVC, fetch, NULL, p, &trap);
    } else {
        if (!mp_darwin_decode(cpu, MP_CPU_SVC, fetch, p, &trap) || trap.pc != pc)
            return "invalid-trap";
        return unsupported_service(trap.kind);
    }
    if (result == MP_DARWIN_INVALID || trap.pc != pc || trap.resume_pc != pc + 4)
        return "invalid-trap";
    if (result == MP_DARWIN_UNSUPPORTED) return unsupported_service(trap.kind);
    if (result != MP_DARWIN_RESUME) return "unexpected-service-result";
    if (p->phase == CLOCK_READY) {
        if (cpu->x[0] != p->page.absolute) return "clock-mismatch";
        p->phase = CLOCK_SAMPLED;
    } else {
        if (p->trace.count != 1 || p->trace.dropped ||
            p->trace.events[0].ticks != p->page.absolute ||
            p->trace.events[0].code != UINT32_C(0x1f070034) ||
            cpu->x[0] || cpu->x[1] || (cpu->nzcv & UINT32_C(0x20000000)))
            return "trace-mismatch";
        p->phase = CLOCK_TRACED;
    }
    return NULL;
}

static int run_transfer(probe *p, mp_cpu *cpu, uint64_t initial_sp) {
    mp_darwin_guest guest;
    if (!mp_darwin_init(&guest, 73)) return 0;
    unsigned calls = 0;
    uint64_t instruction_pc = cpu->pc;
    for (unsigned i = 0; i < INSN_BUDGET; ++i) {
        /* SVC advances the PC, but the report must point to the trap. */
        instruction_pc = cpu->pc;
        p->access_fault = NULL;
        const mp_cpu_stop stop = mp_cpu_run_mapped(cpu, 1, fetch, read_guest,
                                                   write_guest, p);
        if (stop == MP_CPU_LIMIT) continue;
        if (stop == MP_CPU_SVC) {
            if (!p->entered_app || !in_text(&p->app, instruction_pc)) {
                const char *reason = loader_service(p, cpu, instruction_pc);
                if (reason) return failed(p, instruction_pc, reason, calls);
                continue;
            }
            mp_darwin_trap trap = {0};
            const mp_darwin_result result =
                mp_darwin_handle(&guest, cpu, stop, fetch, read_guest, p, &trap);
            if (result == MP_DARWIN_INVALID || trap.pc != instruction_pc ||
                trap.resume_pc != instruction_pc + 4)
                return failed(p, instruction_pc, "invalid-trap", calls);
            if (result == MP_DARWIN_UNSUPPORTED)
                return failed(p, instruction_pc, unsupported_service(trap.kind), calls);
            if (trap.kind != MP_DARWIN_BSD)
                return failed(p, instruction_pc, "unexpected-service", calls);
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
            return failed(p, instruction_pc, "unexpected-service-result", calls);
        }
        if (stop == MP_CPU_FAULT)
            return failed(p, instruction_pc, p->access_fault ? p->access_fault : "cpu-fault", calls);
        return failed(p, instruction_pc, stop == MP_CPU_EXIT ? "unexpected-return" :
                      "unsupported-instruction", calls);
    }
    return failed(p, instruction_pc, "budget-last-retired", calls);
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
    if (!ok) {
        fprintf(stderr, "loader fixture (case=%d): stop=%d at ", mode, (int)stop);
        print_where(p, stop == MP_CPU_SVC ? cpu.pc - 4 : cpu.pc);
        fputc('\n', stderr);
    }
    return ok;
}

int main(int argc, char **argv) {
    probe p = {0};
#ifdef MP_TEST_LOADER_TRANSFER
    if (argc == 4 && !strcmp(argv[1], "--boot-clock")) {
        --argc;
        ++argv;
        if (!mp_clockpage_update(&p.page, UINT64_C(0x1fffffff0), 64) ||
            !mp_bootsvc_init(&p.trace) || !mp_bootsvc_set_time(&p.trace, p.page.absolute))
            return 1;
        p.phase = CLOCK_READY;
    }
#endif
    if (argc != 3) {
#ifdef MP_TEST_LOADER_TRANSFER
        fputs("usage: test-loader-transfer [--boot-clock] <original app> <original linker>\n", stderr);
#else
        fputs("usage: test-loader-entry <original app> <original linker>\n", stderr);
#endif
        return 2;
    }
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
    if (p.phase == CLOCK_TRACED)
        puts("PASS: guest sampled the virtual clock and submitted one checked marker before app entry");
    puts("PASS: original mapped loader transferred into LC_MAIN and the guest produced one byte and exited");
#else
    puts("PASS: mapped original MH_DYLINKER used its entry and read its own stack; invalid frames rejected");
#endif
    return 0;
}
