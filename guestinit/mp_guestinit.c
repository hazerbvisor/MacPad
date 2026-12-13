#include "mp_guestinit.h"

int mp_guestinit_open(mp_guestinit *g, mp_ipc_t *bus, uint32_t kernel,
                      uint32_t task, uint32_t self, uint32_t reply, uint8_t shift) {
    if (!g || !bus || !kernel || !task || task == kernel || !self || !reply ||
        self == reply || self == UINT32_MAX || reply == UINT32_MAX ||
        (shift != 12 && shift != 14)) return 0;
    *g = (mp_guestinit){
        .bus = bus, .kernel = kernel, .self = {task, self, 0},
        .reply = {task, reply, 0}, .page_shift = shift
    };
    return 1;
}

void mp_guestinit_close(mp_guestinit *g) {
    if (!g || !g->bus) return;
    if (g->reply.port) mp_ipc_destroy(g->bus, g->reply.task, g->reply.port);
    if (g->self.port) mp_ipc_destroy(g->bus, g->kernel, g->self.port);
    *g = (mp_guestinit){0};
}

int mp_guestinit_read(void *ctx, uint64_t addr, uint8_t *bytes, size_t n) {
    const mp_guestinit *g = ctx;
    if (!g || !g->bus || !bytes || n != 1 ||
        (addr != MP_GUESTINIT_RO+0x37 && addr != MP_GUESTINIT_RO+0x25))
        return 0;
    *bytes = g->page_shift;
    return 1;
}

mp_darwin_result mp_guestinit_handle(mp_guestinit *g, uint32_t caller, mp_cpu *cpu,
                                     mp_cpu_stop stop, mp_cpu_access fetch,
                                     void *ctx, mp_darwin_trap *trap) {
    if (!g || !g->bus || caller != g->self.task ||
        !mp_darwin_decode(cpu, stop, fetch, ctx, trap)) return MP_DARWIN_INVALID;
    /* Only the no-argument, sign-extended X16 selectors in mach_init.
     * The guest can choose neither the owner nor the recipient of rights. */
    const int self = trap->raw_x16 == MP_GUESTINIT_TASK_SELF;
    if (self ? g->self.port != 0 : (trap->raw_x16 != MP_GUESTINIT_REPLY_PORT ||
                                   !g->self.port || g->reply.port))
        return MP_DARWIN_UNSUPPORTED;
    mp_darwinmsg_name_t *binding = self ? &g->self : &g->reply;
    uint32_t port;
    /* Only self receives a send right. A reply is receive-only. Stage the
     * allocation+grant together on the bounded, pointer-free local bus. */
    mp_ipc_t staged = *g->bus;
    if (mp_ipc_create(&staged, self ? g->kernel : caller, 1, &port) != MP_IPC_OK ||
        (self && mp_ipc_grant_send(&staged, g->kernel, port, caller) != MP_IPC_OK)) {
        cpu->x[0] = 0; /* MACH_PORT_NULL */
        return MP_DARWIN_RESUME;
    }
    *g->bus = staged;
    binding->port = port;
    cpu->x[0] = binding->name;
    return MP_DARWIN_RESUME;
}
