#include "mp_bootstop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "bootstop:%d: %s\n", __LINE__, #test); exit(1); \
} } while (0)

static void contains(const mp_bootroute *r, const char *details) {
    char report[MP_BOOTSTOP_LINE_BYTES];
    const size_t len = mp_bootstop_format(r, report, sizeof report);
    CHECK(len && len == strlen(report) && strstr(report, details));
}

int main(void) {
    mp_image l = {.base = UINT64_C(0x300000000), .text_addr = UINT64_C(0x300000100),
                        .text_size = 8};
    mp_image a = {.base = UINT64_C(0x400000000), .text_addr = UINT64_C(0x400000200),
                        .text_size = 4, .entry = UINT64_C(0x400000200)};
    mp_bootroute r = {.config = {.loader = &l, .app = &a}, .stopped = 1};
    const uint64_t pc = l.text_addr+4;
    r.event = (mp_bootroute_event){.reason = MP_ROUTE_UNSUPPORTED_SERVICE, .pc = pc,
                .selector = 74, .trap = {pc, pc+4, 74, 74, MP_DARWIN_BSD}};
    contains(&r, "phase=standalone-loader reason=unsupported-service trap=loader+0x104 "
                 "access=none svc=bsd:74");

    r.event.selector = r.event.trap.raw_x16 = UINT64_C(0xdeadbeef0000004a);
    contains(&r, "trap=loader+0x104 access=none svc=unclassified");
    r.event.selector = r.event.trap.raw_x16 = 0x10000u;
    r.event.trap.number = 0x10000u;
    contains(&r, "svc=unclassified");
    r.event.trap = (mp_darwin_trap){pc, pc+4, UINT32_MAX, -1, MP_DARWIN_MACH};
    r.event.selector = UINT32_MAX;
    contains(&r, "svc=mach:-1");
    r.event.selector = r.event.trap.raw_x16 = UINT64_MAX;
    contains(&r, "svc=mach:-1");
    r.event.trap = (mp_darwin_trap){pc, pc+4, 0, 0, MP_DARWIN_INDIRECT};
    r.event.selector = 0;
    contains(&r, "svc=indirect");
    r.event.trap = (mp_darwin_trap){pc, pc+4, 0x80000000u, INT32_MIN, MP_DARWIN_PLATFORM};
    r.event.selector = 0x80000000u;
    contains(&r, "svc=platform");
    r.event.trap.kind = MP_DARWIN_MACH;
    contains(&r, "svc=unclassified");
    r.event.trap.kind = MP_DARWIN_PLATFORM;
    r.event.trap.pc = (r.event.pc += 4);
    r.event.trap.resume_pc += 4;
    contains(&r, "trap=outside access=none svc=unclassified");
    r.event.trap.pc = (r.event.pc -= 2);
    r.event.trap.resume_pc -= 2;
    contains(&r, "trap=outside access=none svc=unclassified");

    r.event = (mp_bootroute_event){.reason = MP_ROUTE_UNSUPPORTED_INSN, .pc = pc,
                .denied = MP_ROUTE_FETCH, .address = UINT64_MAX, .size = 4};
    contains(&r, "reason=unsupported-insn pc=loader+0x104 access=none svc=none");
    r.event = (mp_bootroute_event){.reason = MP_ROUTE_FAULT, .pc = pc,
                .denied = MP_ROUTE_WRITE, .address = a.text_addr, .size = 8};
    contains(&r, "reason=fault pc=loader+0x104 access=write svc=none");
    r.event = (mp_bootroute_event){.reason = MP_ROUTE_FAULT, .pc = a.text_addr,
                .denied = MP_ROUTE_FETCH, .address = a.text_addr, .size = 4};
    contains(&r, "reason=fault target=outside access=fetch svc=none");
    r.event.reason = MP_ROUTE_BAD_HANDOFF;
    contains(&r, "reason=rejected-handoff target=app+0x200 access=fetch svc=none");

    r.entered = r.event.app = 1;
    r.event.reason = MP_ROUTE_RETURN;
    contains(&r, "phase=app reason=unexpected-return pc=app+0x200 access=none svc=none");
    mp_image overflow = {.base = 0, .text_addr = UINT64_MAX, .text_size = 2};
    r.config.app = &overflow;
    r.event.pc = UINT64_MAX;
    contains(&r, "pc=outside");
    overflow.text_addr = UINT64_C(0x100000000);
    r.event.pc = overflow.text_addr;
    contains(&r, "pc=outside");

    char before[] = "unaltered";
    char report[MP_BOOTSTOP_LINE_BYTES];
    memcpy(report, before, sizeof before);
    CHECK(!mp_bootstop_format(&r, report, 1) && !memcmp(report, before, sizeof before));
    r.stopped = 0;
    CHECK(!mp_bootstop_format(&r, report, sizeof report) && !strcmp(report, before));
    r.stopped = 1;
    r.event.reason = MP_ROUTE_EXITED;
    CHECK(!mp_bootstop_format(&r, report, sizeof report) && !strcmp(report, before));
    r.event.reason = MP_ROUTE_LIMIT;
    CHECK(!mp_bootstop_format(&r, report, sizeof report) && !strcmp(report, before));
    r.event.reason = MP_ROUTE_FAULT;
    r.entered = 0;
    CHECK(!mp_bootstop_format(&r, report, sizeof report) && !strcmp(report, before));

    puts("PASS: first-stop format bounds, checked sites, canonical selectors and no success claims");
    return 0;
}
