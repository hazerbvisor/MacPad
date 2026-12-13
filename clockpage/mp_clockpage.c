#include "mp_clockpage.h"

static int valid(const mp_clockpage_t *page) {
    return page && page->sleep <= UINT64_MAX - page->absolute;
}

int mp_clockpage_update(mp_clockpage_t *page, uint64_t absolute, uint64_t sleep) {
    if (!valid(page) || absolute < page->absolute || sleep < page->sleep ||
        sleep > UINT64_MAX - absolute) return 0;
    *page = (mp_clockpage_t){absolute, sleep};
    return 1;
}

int mp_clockpage_read(void *context, uint64_t address, uint8_t *bytes, size_t size) {
    const mp_clockpage_t *page = context;
    if (!valid(page) || !bytes) return 0;
    if (size == 1 && (address == MP_CLOCKPAGE_BASE + 0x90 ||
                      address == MP_CLOCKPAGE_BASE + 0x91)) {
        *bytes = 0; /* USER_TIMEBASE_NONE; no continuous hardware clock. */
        return 1;
    }
    if (size != 8 || address != MP_CLOCKPAGE_BASE + 0x98) return 0;
    const uint64_t sample = page->sleep;
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(sample >> (8 * i));
    return 1;
}

int mp_clockpage_read_traced(void *context, uint64_t address, uint8_t *bytes, size_t size) {
    if (address != MP_CLOCKPAGE_BASE + 0x100)
        return mp_clockpage_read(context, address, bytes, size);
    if (!valid(context) || !bytes || size != 4) return 0;
    /* KDEBUG_COMMPAGE_ENABLE_TRACE only. No typefilter or host trace state.
     * Timestamps in the guest event log are absolute, not continuous. */
    bytes[0] = 1;
    bytes[1] = bytes[2] = bytes[3] = 0;
    return 1;
}

mp_darwin_result mp_clockpage_handle(const mp_clockpage_t *page, mp_cpu *cpu,
                                     mp_cpu_stop stop, mp_cpu_access fetch,
                                     void *context, mp_darwin_trap *trap) {
    if (!valid(page) || !mp_darwin_decode(cpu, stop, fetch, context, trap))
        return MP_DARWIN_INVALID;
    if (trap->raw_x16 != MP_CLOCKPAGE_ABSTIME) return MP_DARWIN_UNSUPPORTED;
    cpu->x[0] = page->absolute;
    return MP_DARWIN_RESUME;
}
