#include "mp_bootstop.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *tag;
    uint64_t base, text_start, text_size;
} text_span;

static text_span image_span(const char *tag, const mp_image *image) {
    return (text_span){tag, image->base, image->text_addr, image->text_size};
}

static int relative(text_span s, uint64_t pc, uint32_t *out) {
    if ((pc & 3) || s.text_size < 4 || s.text_size - 1 > UINT64_MAX - s.text_start ||
        s.text_start < s.base || pc < s.text_start ||
        pc - s.text_start > s.text_size - 4 || pc - s.base > UINT32_MAX) return 0;
    *out = (uint32_t)(pc - s.base);
    return 1;
}

static const char *access_name(mp_route_access access) {
    switch (access) {
    case MP_ROUTE_FETCH:   return "fetch";
    case MP_ROUTE_READ:    return "read";
    case MP_ROUTE_WRITE:   return "write";
    case MP_ROUTE_COPYOUT: return "copyout";
    default:              return "none";
    }
}

/* An arbitrary register is not a syscall ID. Only summarize a verified
 * trap with a short, canonical number or one of two fixed special IDs. */
static void selector(const mp_bootroute_event *e, char out[32]) {
    const mp_darwin_trap *t = &e->trap;
    if ((e->pc & 3) || e->pc > UINT64_MAX - 4 ||
        t->pc != e->pc || t->resume_pc != e->pc + 4 ||
        t->raw_x16 != e->selector ||
        (t->raw_x16 != (uint32_t)t->number &&
         t->raw_x16 != (uint64_t)t->number)) return;
    const int32_t n = t->number;
    if (t->kind == MP_DARWIN_INDIRECT && !n) strcpy(out, "indirect");
    else if (t->kind == MP_DARWIN_PLATFORM && n == INT32_MIN) strcpy(out, "platform");
    else if (t->kind == MP_DARWIN_BSD && n > 0 && n <= UINT16_MAX)
        (void)snprintf(out, 32, "bsd:%" PRId32, n);
    else if (t->kind == MP_DARWIN_MACH && n < 0 && n >= -65535)
        (void)snprintf(out, 32, "mach:%" PRId32, n);
}

size_t mp_bootstop_format(const mp_bootroute *r, char *out, size_t capacity) {
    if (!r || !r->stopped || !r->config.loader || !r->config.app || !out || !capacity)
        return 0;
    const mp_bootroute_event *e = &r->event;
    if (!!e->app != !!r->entered) return 0;

    const char *reason, *site = "pc", *access = "none";
    const int trap = e->reason == MP_ROUTE_BAD_SERVICE || e->reason == MP_ROUTE_UNSUPPORTED_SERVICE;
    switch (e->reason) {
    case MP_ROUTE_BAD_SERVICE:
    case MP_ROUTE_UNSUPPORTED_SERVICE:
        reason = e->reason == MP_ROUTE_BAD_SERVICE ? "invalid-service" : "unsupported-service";
        site = "trap";
        break;
    case MP_ROUTE_BAD_HANDOFF:
        reason = "rejected-handoff";
        site = "target";
        access = access_name(e->denied);
        break;
    case MP_ROUTE_FAULT:
        reason = "fault";
        access = access_name(e->denied);
        if (e->denied == MP_ROUTE_FETCH && e->pc == e->address) site = "target";
        break;
    case MP_ROUTE_UNSUPPORTED_INSN: reason = "unsupported-insn"; break;
    case MP_ROUTE_RETURN:           reason = "unexpected-return"; break;
    default:                        return 0;
    }

    const char *phase = e->app ? "app" : "standalone-loader";
    const mp_image *image = e->app ? r->config.app : r->config.loader;
    text_span text = image_span(e->app ? "app" : "loader", image);
#ifdef MP_BOOTROUTE_CACHE_TEST
    if (!e->app && (r->cache.phase == MP_CACHE_ACTIVE || r->cache.phase == MP_CACHE_RESTARTED)) {
        const mp_cachemeta_handoff *h = &r->cache.info.loader;
        phase = "cached-loader";
        text = (text_span){"cache", h->header_va, h->text_va, h->text_size};
    }
#endif
    /* The rejected app entry is an attempted target, not active text. */
    if (e->reason == MP_ROUTE_BAD_HANDOFF) {
        text = e->denied == MP_ROUTE_FETCH && e->address == e->pc &&
            e->pc == r->config.app->entry ?
            image_span("app", r->config.app) : (text_span){0};
    }

    uint32_t offset;
    char location[32] = "outside", svc[32] = "none";
    if (trap) strcpy(svc, "unclassified");
    if (relative(text, e->pc, &offset)) {
        (void)snprintf(location, sizeof location, "%s+0x%" PRIx32, text.tag, offset);
        if (trap) selector(e, svc);
    }

    char line[MP_BOOTSTOP_LINE_BYTES];
    const int n = snprintf(line, sizeof line,
         "first-stop/v1 phase=%s reason=%s %s=%s access=%s svc=%s",
         phase, reason, site, location, access, svc);
    if (n < 0 || (size_t)n >= sizeof line || (size_t)n >= capacity) return 0;
    memcpy(out, line, (size_t)n + 1);
    return (size_t)n;
}
