#include "mp_bootroute.h"

#include <string.h>

typedef struct { uint64_t base, size; } span;

/* Keep PAGEZERO and reservations unavailable even though they have no bytes. */
static int disjoint(const mp_bootroute_config *c) {
    span regions[4 + 2 * MP_IMAGE_SEGMENTS] = {
        {c->stack_base, c->stack_size}, {MP_CLOCKPAGE_BASE, 16384},
        {MP_GUESTINIT_RO, 16384}, {c->empty_base, c->empty_size}
    };
    if ((c->empty_size == 0) != (c->empty_base == 0) ||
        ((c->empty_base | c->empty_size) & 16383)) return 0;
    size_t count = c->empty_size ? 4 : 3;
    const mp_image *images[] = { c->loader, c->app };
    for (size_t k = 0; k < 2; ++k) {
        if (images[k]->segment_count > MP_IMAGE_SEGMENTS) return 0;
        for (size_t i = 0; i < images[k]->segment_count; ++i) {
            const mp_image_segment *s = &images[k]->segments[i];
            regions[count++] = (span){s->vmaddr, s->vmsize};
        }
    }
    for (size_t i = 0; i < count; ++i) {
        const span a = regions[i];
        if (!a.size || a.size > UINT64_MAX - a.base) return 0;
        for (size_t j = 0; j < i; ++j) {
            const span b = regions[j];
            if (a.base < b.base + b.size && b.base < a.base + a.size) return 0;
        }
    }
    return 1;
}

static int frame(const mp_bootroute_config *c, mp_entry_t *out) {
    return mp_entry_decode(c->stack, c->stack_size, c->stack_base, c->sp,
                           c->app->base, out);
}

#ifdef MP_BOOTROUTE_CACHE_TEST
static int pinned_file(const mp_image *image, mp_cachemeta_file ref) {
    const uintptr_t a = (uintptr_t)image->file, b = (uintptr_t)ref.bytes;
    return ref.bytes && ref.size && ref.size == image->size &&
           (a < b ? b-a : a-b) >= ref.size && !memcmp(image->file, ref.bytes, ref.size);
}

static int retained(const mp_bootroute *r) {
    return r->entered && r->config.view_reference.bytes &&
           r->cache.phase == MP_CACHE_RESTARTED && r->cache.map;
}
#endif

int mp_bootroute_open(mp_bootroute *r, const mp_bootroute_config *c) {
    if (!r) return 0;
    *r = (mp_bootroute){0};
    if (!c || !c->loader || !c->app || !c->loader->file || !c->app->file)
        return 0;
#ifdef MP_BOOTROUTE_CACHE_TEST
    const mp_cachemeta_file ref = c->restart_reference, view = c->view_reference;
    if ((ref.bytes || ref.size) &&
        (!pinned_file(c->loader, ref) || !c->cache_pin ||
         !c->cache_pin->config_reference.bytes ||
         c->cache_pin->config_reference.size != MP_CACHEMAP_CONFIG_BYTES)) return 0;
    if ((view.bytes || view.size) && (!ref.bytes || !pinned_file(c->app, view))) return 0;
    if (c->cache_pin && (!c->file_directory || !c->file_count ||
        c->cache_pin->count != c->file_count || c->cache_pin->start != c->empty_base ||
        c->cache_pin->size != c->empty_size)) return 0;
#endif
    const mp_image *a = c->app;
    mp_entry_t entry;
    if (a->filetype != MP_IMAGE_EXECUTE || !a->sealed || a->dependency_count ||
        a->init_count || a->chained.size || a->rebase.size || a->bind.size ||
        a->weak_bind.size || a->lazy_bind.size ||
        strcmp(a->interpreter, c->loader->install_name) || !disjoint(c) ||
        !frame(c, &entry)) return 0;
    r->cpu = (mp_cpu){ .pc = c->loader->entry, .sp = c->sp };
    if (!mp_guestprotect_init(&r->protection, c->loader, &r->cpu) ||
        r->protection.expected.page_size != 16384 ||
        /* Reading another chain format must not silently enable executing
         * it with this route's plain-address store and seal policy. */
        (r->protection.expected.pointer_format != 2 &&
         r->protection.expected.pointer_format != 6) ||
        !mp_darwin_init(&r->process, c->pid) ||
        !mp_clockpage_update(&r->page, c->absolute, c->sleep) ||
        !mp_bootsvc_init(&r->services) ||
        !mp_bootsvc_set_time(&r->services, c->absolute) ||
        !mp_bootsvc_set_empty_region(&r->services, c->empty_size != 0) ||
        (!c->file_directory && (c->files || c->file_count)) ||
        (c->file_directory && (!c->empty_size ||
         !mp_darwinfiles_init(&r->files, c->pid, c->file_directory, c->files, c->file_count))) ||
        !mp_guestinit_open(&r->ports, c->bus, c->kernel, c->pid,
                           c->self_name, c->reply_name, 14)) {
        *r = (mp_bootroute){0};
        return 0;
    }
    r->config = *c;
    return 1;
}

void mp_bootroute_close(mp_bootroute *r) {
    if (!r) return;
#ifdef MP_BOOTROUTE_CACHE_TEST
    mp_cachemap_close(&r->cache.map);
#endif
    mp_guestports_close(&r->endpoints);
    mp_guestinit_close(&r->ports);
    *r = (mp_bootroute){0};
}

static int deny(mp_bootroute *r, mp_route_access kind, uint64_t addr, size_t n) {
    r->event.denied = kind;
    r->event.address = addr;
    r->event.size = n;
    return 0;
}

static int fetch(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    mp_bootroute *r = ctx;
    mp_image *active = r->entered ? r->config.app : r->config.loader;
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (!r->entered && (r->cache.phase == MP_CACHE_READY ||
        r->cache.phase == MP_CACHE_ACTIVE || r->cache.phase == MP_CACHE_RESTARTED)) {
        const int ok = r->cache.phase != MP_CACHE_READY ?
            mp_cachemap_fetch(r->cache.map, addr, dst, n) : mp_image_fetch(active, addr, dst, n);
        if (!ok || n != 4) return deny(r, MP_ROUTE_FETCH, addr, n);
        /* Lookahead may record a word but must never change the active map.
         * Only a retired branch can reach a separate-map fetch boundary. */
        r->cache.from = addr;
        r->cache.word = (uint32_t)dst[0] | (uint32_t)dst[1] << 8 |
                        (uint32_t)dst[2] << 16 | (uint32_t)dst[3] << 24;
        return 1;
    }
#endif
    return mp_image_fetch(active, addr, dst, n) || deny(r, MP_ROUTE_FETCH, addr, n);
}

static uint8_t *stack_span(mp_bootroute *r, uint64_t addr, size_t n) {
    const mp_bootroute_config *c = &r->config;
    uint64_t offset = addr - c->stack_base;
    if (addr < c->stack_base || offset >= c->stack_size || !n ||
        n > c->stack_size - offset) return NULL;
    return c->stack + (size_t)offset;
}

static int read_guest(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    mp_bootroute *r = ctx;
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (retained(r) && addr >= r->cache.info.start &&
        addr - r->cache.info.start < r->cache.info.size)
        return mp_cachemap_read(r->cache.map, addr, dst, n) || deny(r, MP_ROUTE_READ, addr, n);
    if (!r->entered && r->cache.phase == MP_CACHE_RESTARTED) {
        /* This original cached entry only consumes the startup vector and
         * the app's first header page. No reads of disk code or old stack. */
        const uint64_t sp = r->config.sp, base = r->config.app->base;
        if (addr >= sp && addr - sp < 72 && n <= 72 - (addr - sp)) {
            uint8_t *p = stack_span(r, addr, n);
            if (p) { memcpy(dst, p, n); return 1; }
        }
        if (addr >= base && addr - base < 16384 && n <= 16384 - (addr - base) &&
            mp_image_read(r->config.app, addr, dst, n)) return 1;
        return mp_cachemap_read(r->cache.map, addr, dst, n) || deny(r, MP_ROUTE_READ, addr, n);
    }
    if (r->cache.phase == MP_CACHE_ACTIVE)
        return mp_cachemap_read(r->cache.map, addr, dst, n) || deny(r, MP_ROUTE_READ, addr, n);
    if (r->cache.phase == MP_CACHE_READY && mp_cachemap_read(r->cache.map, addr, dst, n))
        return 1;
#endif
    uint8_t *p = stack_span(r, addr, n);
    if (p) { memcpy(dst, p, n); return 1; }
    if (!r->entered &&
        (mp_clockpage_read_traced(&r->page, addr, dst, n) ||
         mp_guestinit_read(&r->ports, addr, dst, n) ||
         mp_guestprotect_read(&r->protection, addr, dst, n))) return 1;
    return mp_image_read(r->config.app, addr, dst, n) || deny(r, MP_ROUTE_READ, addr, n);
}

static int write_guest(void *ctx, uint64_t addr, uint8_t *src, size_t n) {
    mp_bootroute *r = ctx;
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (!r->entered && r->cache.phase == MP_CACHE_RESTARTED)
        return deny(r, MP_ROUTE_WRITE, addr, n);
    if (r->cache.phase == MP_CACHE_ACTIVE)
        return mp_cachemap_write(r->cache.map, addr, src, n) || deny(r, MP_ROUTE_WRITE, addr, n);
#endif
    uint8_t *p = stack_span(r, addr, n);
    if (p) { memcpy(p, src, n); return 1; }
    if (r->entered ? mp_image_write(r->config.app, addr, src, n) :
                     mp_guestprotect_write(&r->protection, addr, src, n)) return 1;
    return deny(r, MP_ROUTE_WRITE, addr, n);
}

/* A service copyout must not become a guest rebase store. */
static int copyout(void *ctx, uint64_t addr, uint8_t *src, size_t n) {
    mp_bootroute *r = ctx;
    uint8_t *p = stack_span(r, addr, n);
    if (!p) return deny(r, MP_ROUTE_COPYOUT, addr, n);
    memcpy(p, src, n);
    return 1;
}

/* Guest names may come from a loader page or its private stack. In
 * particular, a pathname lookup must not consume a clock-page read. */
static int read_path(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    mp_bootroute *r = ctx;
    uint8_t *p = stack_span(r, addr, n);
    if (p) { memcpy(dst, p, n); return 1; }
    return mp_guestprotect_read(&r->protection, addr, dst, n) ||
           deny(r, MP_ROUTE_READ, addr, n);
}

static void revoke_files(mp_bootroute *r) {
    mp_darwinfiles_clear(&r->files);
    r->config.file_directory = NULL;
    r->config.files = NULL;
    r->config.file_count = 0;
    r->cache_miss = 0;
}

static uint8_t *app_window(void *ctx, uint64_t addr, size_t n, int writable) {
    mp_bootroute *r = ctx;
    uint8_t *p = stack_span(r, addr, n);
    if (!p) deny(r, writable ? MP_ROUTE_COPYOUT : MP_ROUTE_READ, addr, n);
    return p;
}

#ifdef MP_BOOTROUTE_CACHE_TEST
static int cache_copyin(void *ctx, uint64_t addr, uint8_t *dst, size_t n) {
    mp_bootroute *r = ctx;
    uint8_t *p = stack_span(r, addr, n);
    if (!p) return deny(r, MP_ROUTE_READ, addr, n);
    memcpy(dst, p, n);
    return 1;
}

static mp_darwin_result unsupported(mp_bootroute *r) {
    return mp_darwin_decode(&r->cpu, MP_CPU_SVC, fetch, r, &r->event.trap) ?
           MP_DARWIN_UNSUPPORTED : MP_DARWIN_INVALID;
}

/* Only the retired branch into the exact pinned entry can activate a
 * cache. Call mode requires BLR and a matching RET; restart mode requires
 * BR X3 and never returns to disk. Neither mode assigns PC, LR or X0. */
static int cache_boundary(mp_bootroute *r) {
    const mp_cpu *cpu = &r->cpu;
    const uint32_t w = r->cache.word;
    unsigned reg = (w >> 5) & 31;
    uint8_t bytes[4];
    if (r->config.restart_reference.bytes) {
        /* A distinct contract: no BLR, no return to the disk image. Check
         * the guest-produced ABI values before switching the fetch view.
         * A label or matching UUID is not a substitute for either pin. */
        const mp_bootroute_config *c = &r->config;
        mp_entry_t entry;
        if (r->cache.phase != MP_CACHE_READY || w != UINT32_C(0xd61f0060) ||
            !r->cache.info.config_va || !r->protection.seal_pc || !c->loader->sealed ||
            !r->ports.self.port || !r->ports.reply.port || !frame(c, &entry) ||
            cpu->sp != entry.args.sp || cpu->x[0] != cpu->sp || cpu->x[1] != c->loader->base ||
            cpu->x[2] != r->cache.info.start || cpu->x[3] != cpu->pc ||
            cpu->pc != r->cache.info.loader.entry_va || cpu->x[4] != c->absolute + c->sleep ||
            memcmp(c->loader->uuid, c->cache_pin->bootstrap.image_uuid, 16) ||
            !mp_cachemap_fetch(r->cache.map, cpu->pc, bytes, 4)) return 0;
        r->cache.phase = MP_CACHE_RESTARTED;
        r->event = (mp_bootroute_event){ .reason = MP_ROUTE_CACHE_RESTART, .pc = cpu->pc };
        return 1;
    }
    if (r->cache.phase == MP_CACHE_READY && cpu->pc == r->cache.info.loader.entry_va &&
        (w & UINT32_C(0xfffffc1f)) == UINT32_C(0xd63f0000) && reg < 30 &&
        cpu->x[reg] == cpu->pc && cpu->x[30] == r->cache.from + 4 &&
        !(cpu->sp & 15) && stack_span(r, cpu->sp, 16) &&
        mp_image_fetch(r->config.loader, cpu->x[30], bytes, 4) &&
        mp_cachemap_fetch(r->cache.map, cpu->pc, bytes, 4)) {
        r->cache.link = cpu->x[30];
        r->cache.sp = cpu->sp;
        r->cache.phase = MP_CACHE_ACTIVE;
        r->event = (mp_bootroute_event){ .reason = MP_ROUTE_CACHE_CALL, .pc = cpu->pc };
        return 1;
    }
    if (r->cache.phase == MP_CACHE_ACTIVE && w == UINT32_C(0xd65f03c0) &&
        cpu->pc == r->cache.link && cpu->x[30] == r->cache.link && cpu->sp == r->cache.sp &&
        mp_image_fetch(r->config.loader, cpu->pc, bytes, 4)) {
        r->cache.phase = MP_CACHE_RETURNED;
        r->event = (mp_bootroute_event){ .reason = MP_ROUTE_CACHE_RETURN, .pc = cpu->pc };
        return 1;
    }
    return 0;
}
#endif

static mp_darwin_result service(mp_bootroute *r) {
    mp_cpu *cpu = &r->cpu;
    mp_darwin_trap *trap = &r->event.trap;
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (retained(r) && cpu->x[16] == 294)
        return mp_cachemap_query(r->cache.map, cpu, MP_CPU_SVC, fetch, copyout, r, trap);
#endif
    if (r->entered && r->endpoints.task) {
        switch (cpu->x[16]) {
        case MP_GUESTINIT_TASK_SELF:
        case MP_GUESTPORTS_ALLOCATE:
        case MP_GUESTPORTS_DEALLOC:
        case MP_GUESTPORTS_MOD_REFS:
        case MP_GUESTPORTS_MOVE:
        case MP_GUESTPORTS_INSERT:
        case MP_GUESTPORTS_MSG2:
        case MP_GUESTPORTS_KQUEUE:
        case MP_GUESTPORTS_KEVENT:
        case MP_GUESTPORTS_CLOSE:
            return mp_guestports_handle(&r->endpoints, r->process.pid, cpu, MP_CPU_SVC,
                                        fetch, app_window, r, trap);
        }
    }
    if (r->entered)
        return mp_darwin_handle(&r->process, cpu, MP_CPU_SVC, fetch, read_guest, r, trap);
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (r->config.cache_pin) {
        if (r->cache.phase == MP_CACHE_ACTIVE || r->cache.phase == MP_CACHE_RESTARTED)
            return unsupported(r);
        if (r->config.restart_reference.bytes) {
            /* The disk loader seals itself after the empty query, before
             * guest cache file I/O. No service can continue after restart. */
            if (cpu->x[16] == 74 && (!r->cache_miss || r->cache.map || r->protection.seal_pc))
                return unsupported(r);
            if (r->cache_miss && !r->protection.seal_pc && cpu->x[16] != 74) return unsupported(r);
        } else if (cpu->x[16] == 74 && r->cache.phase != MP_CACHE_RETURNED)
            return unsupported(r);
        if (cpu->x[16] == 536 && r->cache_miss)
            return mp_cacherequest_handle(&r->cache.map, r->config.cache_pin,
                                          &r->services, &r->files, r->process.pid,
                                          cpu, MP_CPU_SVC, fetch, cache_copyin, r, trap);
        if (cpu->x[16] == 294 && r->cache.map) {
            if (r->cache.phase != MP_CACHE_EMPTY) return unsupported(r);
            for (size_t i = 0; i < MP_GUESTFS_MAX_HANDLES; ++i)
                if (r->files.fs.handles[i].id) return unsupported(r);
            mp_darwin_result status = mp_cachemap_query(r->cache.map, cpu, MP_CPU_SVC,
                                                        fetch, copyout, r, trap);
            if (status == MP_DARWIN_RESUME && !cpu->x[0] &&
                mp_cachemap_describe(r->cache.map, &r->cache.info)) {
                revoke_files(r);
                r->cache.phase = MP_CACHE_READY;
            }
            return status;
        }
    }
#endif
    /* Select once by the full register. The selected service independently
     * rechecks the retired instruction before changing any virtual state. */
    switch (cpu->x[16]) {
    case MP_CLOCKPAGE_ABSTIME:
        return mp_clockpage_handle(&r->page, cpu, MP_CPU_SVC, fetch, r, trap);
    case MP_GUESTINIT_TASK_SELF:
    case MP_GUESTINIT_REPLY_PORT:
        return mp_guestinit_handle(&r->ports, r->process.pid, cpu, MP_CPU_SVC, fetch, r, trap);
    case 74: /* BSD mprotect */
        return mp_guestprotect_handle(&r->protection, MP_CPU_SVC, trap);
    case 294: { /* shared_region_check_np: only an actual ENOMEM enables fallback. */
        mp_darwin_result result =
            mp_bootsvc_handle(&r->services, cpu, MP_CPU_SVC, fetch, copyout, r, trap);
        if (result == MP_DARWIN_RESUME && r->files.owner && cpu->x[0] == 12 &&
            (cpu->nzcv & UINT32_C(0x20000000))) r->cache_miss = 1;
        return result;
    }
    case 5: case 398: case 463: case 464: /* open, openat (also nocancel) */
    case 6: case 399: case 153: case 414: /* close, pread */
        if (r->cache_miss && r->files.owner == r->process.pid)
            return mp_darwinfiles_handle(&r->files, cpu, MP_CPU_SVC, fetch,
                                         read_path, copyout, r, trap);
        /* fall through */
    default:
        return mp_bootsvc_handle(&r->services, cpu, MP_CPU_SVC, fetch, copyout, r, trap);
    }
}

static int accept_handoff(mp_bootroute *r) {
    mp_entry_t entry;
    uint8_t word[4];
    const mp_cpu *c = &r->cpu;
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (r->config.restart_reference.bytes) {
        const unsigned reg = (r->cache.word >> 5) & 31;
        if (r->cache.phase != MP_CACHE_RESTARTED ||
            (r->cache.word & UINT32_C(0xfffffc1f)) != UINT32_C(0xd61f0000) ||
            reg >= 31 || c->x[reg] != c->pc) return 0;
    } else if (r->config.cache_pin && r->cache.phase != MP_CACHE_RETURNED) return 0;
#endif
    return r->ports.self.port && r->ports.reply.port && r->protection.seal_pc &&
           r->config.loader->sealed && frame(&r->config, &entry) &&
           c->sp == entry.args.sp && c->x[0] == entry.args.argc &&
           c->x[1] == entry.args.argv && c->x[2] == entry.args.envp &&
           c->x[3] == entry.args.apple && mp_image_fetch(r->config.app, c->pc, word, 4);
}

const mp_bootroute_event *mp_bootroute_next(mp_bootroute *r, size_t budget,
                                             mp_cpu_backend backend, void *context) {
    if (!r || !r->config.loader || !budget) return NULL;
    mp_bootroute_event *e = &r->event;
    if (r->stopped) return e;
    *e = (mp_bootroute_event){.app = r->entered};
    const mp_cpu_stop stop = mp_cpu_run_mapped_with_backend(&r->cpu, budget, fetch,
                                    read_guest, write_guest, r, backend, context);
    e->pc = r->cpu.pc;
    switch (stop) {
    case MP_CPU_LIMIT:
        e->reason = MP_ROUTE_LIMIT;
        return e;
    case MP_CPU_SVC:
        e->pc -= 4;
        e->selector = r->cpu.x[16];
        switch (service(r)) {
        case MP_DARWIN_RESUME: e->reason = MP_ROUTE_RESUME; return e;
        case MP_DARWIN_EXITED: e->reason = MP_ROUTE_EXITED; break;
        case MP_DARWIN_UNSUPPORTED: e->reason = MP_ROUTE_UNSUPPORTED_SERVICE; break;
        default: e->reason = MP_ROUTE_BAD_SERVICE; break;
        }
        break;
    case MP_CPU_FAULT:
        /* A branch target is checked on its first fetch. Do not change the
         * map in a speculative backend fetch or advance the guest PC here. */
#ifdef MP_BOOTROUTE_CACHE_TEST
        if (!r->entered && e->denied == MP_ROUTE_FETCH && e->address == e->pc &&
            cache_boundary(r)) return e;
#endif
        if (!r->entered && e->denied == MP_ROUTE_FETCH && e->address == e->pc &&
            e->pc == r->config.app->entry) {
            if (!accept_handoff(r)) { e->reason = MP_ROUTE_BAD_HANDOFF; break; }
            revoke_files(r);
#ifdef MP_BOOTROUTE_CACHE_TEST
            if (!r->config.view_reference.bytes) mp_cachemap_close(&r->cache.map);
#endif
            r->entered = 1;
            *e = (mp_bootroute_event){ .reason = MP_ROUTE_HANDOFF, .pc = e->pc };
            return e;
        }
        e->reason = MP_ROUTE_FAULT;
        break;
    case MP_CPU_UNSUPPORTED: e->reason = MP_ROUTE_UNSUPPORTED_INSN; break;
    default: e->reason = MP_ROUTE_RETURN; break;
    }
    revoke_files(r);
#ifdef MP_BOOTROUTE_CACHE_TEST
    mp_cachemap_close(&r->cache.map);
#endif
    r->stopped = 1;
    return e;
}
