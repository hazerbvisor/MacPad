#include "mp_bootsvc.h"

enum {
    BSD_GETTIMEOFDAY = 116,
    BSD_KDEBUG_TRACE64 = 179,
    BSD_KDEBUG_TRACE = 180,
    BSD_SHARED_REGION_CHECK = 294,
    DYLD_CLASS = 31,
    EMPTY_REGION = 12,
    BAD_ADDRESS = 14
};
#define CARRY UINT32_C(0x20000000)
#define MACH_TIMEBASE_INFO (UINT64_MAX - 88) /* X16 = sign-extended -89 */

int mp_bootsvc_init(mp_bootsvc_t *svc) {
    if (!svc) return 0;
    *svc = (mp_bootsvc_t){0};
    return 1;
}

int mp_bootsvc_set_time(mp_bootsvc_t *svc, uint64_t ticks) {
    if (!svc || ticks < svc->ticks) return 0;
    svc->ticks = ticks;
    return 1;
}

int mp_bootsvc_set_empty_region(mp_bootsvc_t *svc, int empty) {
    if (!svc || (empty != 0 && empty != 1)) return 0;
    svc->region_empty = empty;
    return 1;
}

static int copy_word(mp_cpu_access write, void *ctx, uint64_t addr, uint64_t value) {
    if (!write || !addr || addr > UINT64_MAX - 7) return 0;
    uint8_t bytes[8];
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(value >> (i * 8));
    return write(ctx, addr, bytes, sizeof bytes) == 1;
}

static mp_darwin_result bsd_result(mp_cpu *cpu, unsigned error) {
    cpu->x[0] = error;
    cpu->x[1] = 0;
    cpu->nzcv = (cpu->nzcv & ~CARRY) | (error ? CARRY : 0);
    return MP_DARWIN_RESUME;
}

mp_darwin_result mp_bootsvc_handle(mp_bootsvc_t *svc, mp_cpu *cpu,
                                   mp_cpu_stop stop, mp_cpu_access fetch,
                                   mp_cpu_access write, void *context,
                                   mp_darwin_trap *trap) {
    if (!svc || svc->count > MP_BOOTSVC_CAPACITY ||
        !mp_darwin_decode(cpu, stop, fetch, context, trap))
        return MP_DARWIN_INVALID;

    switch (trap->raw_x16) {
    case BSD_SHARED_REGION_CHECK:
        /* A reserved but empty region fails before copyout. Zero means
         * unmap; -1 ends map-with-linking. Neither is an address query. */
        if (svc->region_empty != 1 || !cpu->x[0] || cpu->x[0] == UINT64_MAX)
            return MP_DARWIN_UNSUPPORTED;
        return bsd_result(cpu, EMPTY_REGION);
    case BSD_GETTIMEOFDAY:
        /* Only the optional absolute-time copyout, never civil time. */
        if (cpu->x[0] || cpu->x[1] || !cpu->x[2]) return MP_DARWIN_UNSUPPORTED;
        return bsd_result(cpu, copy_word(write, context, cpu->x[2], svc->ticks)
                                 ? 0 : BAD_ADDRESS);
    case MACH_TIMEBASE_INFO:
        /* Two consecutive guest u32 fields: numerator=1, denominator=1.
         * Fail closed rather than claiming success after a failed copyout.
         * Mach scalar return is not a BSD errno/carry pair. */
        if (!copy_word(write, context, cpu->x[0], UINT64_C(0x100000001)))
            return MP_DARWIN_UNSUPPORTED;
        cpu->x[0] = 0;
        return MP_DARWIN_RESUME;
    case BSD_KDEBUG_TRACE64:
    case BSD_KDEBUG_TRACE:
        /* Only DBG_DYLD IDs. No argument, pointer or string is exported. */
        if ((cpu->x[0] >> 24) != DYLD_CLASS) return MP_DARWIN_UNSUPPORTED;
        if (svc->count < MP_BOOTSVC_CAPACITY) {
            svc->events[svc->count++] = (mp_bootsvc_event_t){
                .ticks = svc->ticks, .code = (uint32_t)cpu->x[0]
            };
        } else if (svc->dropped < UINT32_MAX) {
            ++svc->dropped;
        }
        return bsd_result(cpu, 0);
    default:
        return MP_DARWIN_UNSUPPORTED;
    }
}
