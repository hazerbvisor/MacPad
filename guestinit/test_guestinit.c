#include "mp_guestinit.h"
#include "../guestprotect/mp_guestprotect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CAP = 4*1024*1024, TASK = 17, KERNEL = 99, PEER = 34, SELF = 0x103, REPLY = 0x203 };
enum mode { VALID, FULL, ONE_LEFT, PAGE_MISMATCH, WRONG_TASK, ALIAS, OUT_OF_ORDER, REPEAT };
typedef struct {
    mp_guestprotect path;
    mp_guestinit init;
    unsigned kernel_reads, user_reads;
} session;

static int fetch(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    return mp_guestprotect_fetch(&((session *)ctx)->path, a, p, n);
}
static int read_guest(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    session *s = ctx;
    if (a >= MP_GUESTINIT_RO && a-MP_GUESTINIT_RO < 0x4000) {
        if (!mp_guestinit_read(&s->init, a, p, n)) return 0;
        if (a == MP_GUESTINIT_RO+0x37) ++s->kernel_reads;
        if (a == MP_GUESTINIT_RO+0x25) ++s->user_reads;
        return 1;
    }
    return mp_guestprotect_read(&s->path, a, p, n);
}
static int write_guest(void *ctx, uint64_t a, uint8_t *p, size_t n) {
    return mp_guestprotect_write(&((session *)ctx)->path, a, p, n);
}
static mp_cpu_stop run(session *s) {
    return mp_cpu_run_mapped(s->path.cpu, 512, fetch, read_guest, write_guest, s);
}
static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static int check(const uint8_t *file, size_t n, enum mode mode) {
    mp_ipc_t bus = {0}, before;
    mp_image image = {0};
    mp_cpu cpu = {0}, snapshot;
    mp_darwin_trap trap = {0};
    session s = {0};
    mp_guestinit *g = &s.init;
    uint8_t b[16] = {0};
    size_t len;
    int ok = 0;
#define REQUIRE(rule) do { if (!(rule)) { fprintf(stderr, "guestinit: mode %d line %d\n", \
    (int)mode, __LINE__); goto done; } } while (0)
    REQUIRE(mp_image_open_bootstrap(&image, file, n, UINT64_C(0x310000000)));
    cpu.pc = image.entry;
    REQUIRE(mp_guestprotect_init(&s.path, &image, &cpu));
    REQUIRE(!mp_guestinit_open(g, &bus, TASK, TASK, SELF, REPLY, 14) &&
            !mp_guestinit_open(g, &bus, KERNEL, TASK, SELF, SELF, 14) &&
            !mp_guestinit_open(g, &bus, KERNEL, TASK, 0, REPLY, 14) &&
            !mp_guestinit_open(g, &bus, KERNEL, TASK, SELF, UINT32_MAX, 14) &&
            !mp_guestinit_open(g, &bus, KERNEL, TASK, SELF, REPLY, 13));
    REQUIRE(mp_guestinit_open(g, &bus, KERNEL, TASK, SELF, REPLY, mode==PAGE_MISMATCH ? 12 : 14));
    REQUIRE(!mp_guestinit_read(g, MP_GUESTINIT_RO+0x24, b, 1) &&
            !mp_guestinit_read(g, MP_GUESTINIT_RO+0x25, b, 2) &&
            !mp_guestinit_read(g, MP_GUESTINIT_RO+0x37, b, 0) &&
            !mp_guestinit_read(g, UINT64_C(0xfffffc037), b, 1) && !b[0] &&
            !fetch(&s, MP_GUESTINIT_RO, b, 4) && !write_guest(&s, MP_GUESTINIT_RO+0x25, b, 1));
    uint32_t peer;
    const int occupied = mode == FULL ? MP_IPC_MAX_PORTS :
                         mode == ONE_LEFT ? MP_IPC_MAX_PORTS-1 : 1;
    for (int i=0; i<occupied; ++i) REQUIRE(mp_ipc_create(&bus, PEER, 1, &peer)==MP_IPC_OK);
    REQUIRE(mp_ipc_grant_send(&bus, PEER, peer, PEER)==MP_IPC_OK &&
            mp_ipc_send(&bus, PEER, peer, "ok", 2)==MP_IPC_OK);
    for (int second=0; second<=1; ++second) {
        mp_cpu_stop stop = run(&s);
        REQUIRE(stop == MP_CPU_SVC && !image.sealed && s.path.store_pc[0] && s.path.store_pc[1] &&
                cpu.x[16] == (second ? MP_GUESTINIT_REPLY_PORT : MP_GUESTINIT_TASK_SELF));
        if (mode == ALIAS) cpu.x[16] &= UINT32_MAX;
        if (mode == OUT_OF_ORDER) cpu.x[16] = MP_GUESTINIT_REPLY_PORT;
        if (mode == REPEAT && second) cpu.x[16] = MP_GUESTINIT_TASK_SELF;
        memcpy(&snapshot, &cpu, sizeof cpu);
        memcpy(&before, &bus, sizeof bus);
        const mp_darwin_result result = mp_guestinit_handle(g, mode==WRONG_TASK ? PEER : TASK,
                                                           &cpu, stop, fetch, &s, &trap);
        if (mode==ALIAS || mode==WRONG_TASK || mode==OUT_OF_ORDER || (mode==REPEAT && second)) {
            REQUIRE(result == (mode==WRONG_TASK ? MP_DARWIN_INVALID : MP_DARWIN_UNSUPPORTED) &&
                    !memcmp(&cpu, &snapshot, sizeof cpu) && !memcmp(&before, &bus, sizeof bus));
            ok = 1;
            goto done;
        }
        REQUIRE(result == MP_DARWIN_RESUME && trap.pc == cpu.pc-4);
        if (mode==FULL || (mode==ONE_LEFT && second)) {
            REQUIRE(!cpu.x[0] && !memcmp(&before, &bus, sizeof bus) &&
                    run(&s)==MP_CPU_EXIT && cpu.x[0]==64 && !image.sealed);
            ok = 1;
            goto done;
        }
        snapshot.x[0] = second ? REPLY : SELF;
        REQUIRE(!memcmp(&snapshot, &cpu, sizeof cpu));
    }
    const uint32_t self = g->self.port, reply = g->reply.port;
    REQUIRE(self && reply && self != reply && self != SELF && reply != REPLY);
    REQUIRE(mp_ipc_send(&bus, PEER, self, NULL, 0)==MP_IPC_DENIED &&
            mp_ipc_send(&bus, TASK, self, NULL, 0)==MP_IPC_OK &&
            mp_ipc_receive(&bus, TASK, self, b, 16, &len, NULL)==MP_IPC_DENIED &&
            mp_ipc_receive(&bus, KERNEL, self, b, 16, &len, NULL)==MP_IPC_OK &&
            mp_ipc_send(&bus, TASK, reply, NULL, 0)==MP_IPC_DENIED &&
            mp_ipc_receive(&bus, TASK, reply, b, 16, &len, NULL)==MP_IPC_EMPTY &&
            mp_ipc_receive(&bus, PEER, reply, b, 16, &len, NULL)==MP_IPC_DENIED);
    const mp_cpu_stop stop = run(&s);
    REQUIRE(s.kernel_reads == 1 && s.user_reads == 1 &&
            mp_image_read(&image, image.data_addr, b, 16) && u32(b)==17 && u32(b+4)==SELF &&
            u32(b+8)==25 && u32(b+12)==REPLY);
    if (mode==PAGE_MISMATCH) {
        REQUIRE(stop==MP_CPU_EXIT && cpu.x[0]==64 && !image.sealed);
    } else {
        REQUIRE(stop==MP_CPU_SVC && cpu.x[16]==74 &&
                mp_guestprotect_handle(&s.path, stop, &trap)==MP_DARWIN_RESUME &&
                image.sealed && run(&s)==MP_CPU_FAULT && cpu.x[0]==42 &&
                mp_image_fetch(&image, cpu.pc, b, 4) && u32(b)==0xf900003f);
    }
    mp_guestinit_close(g);
    REQUIRE(mp_ipc_send(&bus, TASK, self, NULL, 0)==MP_IPC_NO_PORT &&
            mp_ipc_receive(&bus, TASK, reply, b, 16, &len, NULL)==MP_IPC_NO_PORT &&
            mp_ipc_receive(&bus, PEER, peer, b, 16, &len, NULL)==MP_IPC_OK &&
            len==2 && !memcmp(b, "ok", 2) && !mp_guestinit_read(g, MP_GUESTINIT_RO+0x25, b, 1));
    ok = 1;
done:
    mp_guestinit_close(g);
    mp_image_close(&image);
    return ok;
#undef REQUIRE
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    for (int i=1; i<=2; ++i) {
        FILE *f = fopen(argv[i], "rb");
        if (!f) return 1;
        uint8_t *file = malloc(CAP+1u);
        const size_t n = file ? fread(file, 1, CAP+1u, f) : 0;
        int ok = n && n<=CAP && !ferror(f) && feof(f);
        fclose(f);
        for (int j=VALID; ok && j<=REPEAT; ++j) ok = check(file, n, (enum mode)j);
        free(file);
        if (!ok) return 1;
    }
    puts("PASS: both original guest layouts rebased, cached two local names, read page shifts and sealed; bad calls and resource limits checked");
    return 0;
}
