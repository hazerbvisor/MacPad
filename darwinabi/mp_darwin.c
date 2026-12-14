#include "mp_darwin.h"

#include <string.h>

/* Darwin guest numbers, not errno or syscall constants from the build host. */
enum {
    BSD_EXIT = 1, BSD_WRITE = 4, BSD_GETPID = 20,
    BAD_FD = 9, BAD_ADDRESS = 14, NO_SPACE = 28
};
#define CARRY UINT32_C(0x20000000)

int mp_darwin_init(mp_darwin_guest *guest, uint32_t pid) {
    if (!guest || !pid || pid > INT32_MAX) return 0;
    *guest = (mp_darwin_guest){ .pid = pid };
    return 1;
}

int mp_darwin_decode(const mp_cpu *cpu, mp_cpu_stop stop, mp_cpu_access fetch,
                     void *context, mp_darwin_trap *trap) {
    static const uint8_t svc[] = {0x01, 0x10, 0x00, 0xd4}; /* svc #0x80 */
    uint8_t word[4];
    if (!cpu || stop != MP_CPU_SVC || !fetch || !trap || cpu->pc < 4 ||
        (cpu->pc & 3) || fetch(context, cpu->pc - 4, word, 4) != 1 ||
        memcmp(word, svc, sizeof svc)) return 0;
    const uint64_t raw = cpu->x[16];
    const uint32_t lo = (uint32_t)raw;
    /* Preserve the signed selector without a narrowing signed overflow. */
    const int32_t num = lo <= INT32_MAX ? (int32_t)lo : -1 - (int32_t)~lo;
    const mp_darwin_kind kind = num == INT32_MIN ? MP_DARWIN_PLATFORM :
                                num < 0 ? MP_DARWIN_MACH :
                                !raw ? MP_DARWIN_INDIRECT : MP_DARWIN_BSD;
    *trap = (mp_darwin_trap){ cpu->pc - 4, cpu->pc, raw, num, kind };
    return 1;
}

static mp_darwin_result reply(mp_cpu *cpu, uint64_t result, int error) {
    cpu->x[0] = result;
    cpu->x[1] = 0;
    cpu->nzcv = (cpu->nzcv & ~CARRY) | (error ? CARRY : 0);
    return MP_DARWIN_RESUME;
}

static mp_darwin_result write_stream(mp_darwin_guest *guest, mp_cpu *cpu,
                                     mp_cpu_access read, void *context) {
    if (cpu->x[0] != 1 && cpu->x[0] != 2) return reply(cpu, BAD_FD, 1);
    mp_darwin_stream *stream = cpu->x[0] == 1 ? &guest->out : &guest->err;
    const uint64_t addr = cpu->x[1], n = cpu->x[2];
    if (n > sizeof stream->bytes - stream->size) return reply(cpu, NO_SPACE, 1);
    if (!n) return reply(cpu, 0, 0);
    uint8_t scratch[MP_DARWIN_CAPACITY];
    if (!read || n - 1 > UINT64_MAX - addr ||
        read(context, addr, scratch, (size_t)n) != 1)
        return reply(cpu, BAD_ADDRESS, 1);
    memcpy(stream->bytes + stream->size, scratch, (size_t)n);
    stream->size += (size_t)n;
    return reply(cpu, n, 0);
}

static int live(const mp_darwin_guest *guest) {
    return guest && guest->pid && guest->pid <= INT32_MAX && !guest->exited &&
           guest->out.size <= MP_DARWIN_CAPACITY && guest->err.size <= MP_DARWIN_CAPACITY;
}

mp_darwin_result mp_darwin_handle(mp_darwin_guest *guest, mp_cpu *cpu,
                                  mp_cpu_stop stop, mp_cpu_access fetch,
                                  mp_cpu_access read, void *context,
                                  mp_darwin_trap *trap) {
    if (!live(guest) || !mp_darwin_decode(cpu, stop, fetch, context, trap))
        return MP_DARWIN_INVALID;

    /* Use the full register, not a truncated BSD selector: no aliases,
     * indirect calls, Mach traps or platform calls reach these cases. */
    switch (trap->raw_x16) {
    case BSD_GETPID:
        return reply(cpu, guest->pid, 0);
    case BSD_WRITE:
        return write_stream(guest, cpu, read, context);
    case BSD_EXIT:
        guest->status = (uint8_t)cpu->x[0];
        guest->exited = 1;
        return MP_DARWIN_EXITED;
    default:
        return MP_DARWIN_UNSUPPORTED;
    }
}

mp_darwin_result mp_darwin_handle_tsd(const mp_darwin_guest *guest, mp_cpu *cpu,
                                      mp_cpu_stop stop, mp_cpu_access fetch,
                                      void *context, uint64_t thread_base,
                                      mp_darwin_trap *trap) {
    if (!live(guest) || !cpu || !thread_base || (thread_base & 7) ||
        thread_base > UINT64_MAX - 15 ||
        (cpu->tpidrro_el0 && cpu->tpidrro_el0 != thread_base) ||
        !mp_darwin_decode(cpu, stop, fetch, context, trap))
        return MP_DARWIN_INVALID;

    /* No BSD reply convention here. Keep NZCV, X1 and the separate
     * writable TPIDR_EL0 intact. Never truncate either selector. */
    if (trap->raw_x16 != UINT64_C(0x80000000)) return MP_DARWIN_UNSUPPORTED;
    switch (cpu->x[3]) {
    case 2:
        if (cpu->x[0] && cpu->x[0] != thread_base) return MP_DARWIN_UNSUPPORTED;
        cpu->tpidrro_el0 = cpu->x[0]; /* Zero clears the guest binding. */
        return MP_DARWIN_RESUME;
    case 3:
        cpu->x[0] = cpu->tpidrro_el0;
        return MP_DARWIN_RESUME;
    default:
        return MP_DARWIN_UNSUPPORTED;
    }
}
