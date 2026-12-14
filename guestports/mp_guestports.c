#include "mp_guestports.h"

/* Guest wire values; these are neither host constants nor host ports. */
enum {
    RIGHT_RECEIVE = 1, RIGHT_SET = 3, MAKE_SEND = 20, QUEUE_DEPTH = 5,
    NO_SPACE = 3, RESOURCE_SHORTAGE = 6, NOT_IN_SET = 12, INVALID_NAME = 15,
    INVALID_RIGHT = 17,
    SEND_INVALID_DEST = 0x10000003, SEND_TIMED_OUT = 0x10000004,
    RCV_INVALID_NAME = 0x10004002, RCV_TIMED_OUT = 0x10004003
};
#define SEND_NOW UINT64_C(0x400000011) /* MQ_CALL | SEND_MSG | SEND_TIMEOUT */
#define RECV_NOW UINT64_C(0x102)       /* RCV_MSG | RCV_TIMEOUT */

int mp_guestports_open(mp_guestports *p, mp_guestinit *task, uint32_t first) {
    if (!p || !task || !task->bus || !first ||
        first >= UINT32_MAX - (MP_IPC_MAX_PORTS - 1u) * 0x100u) return 0;
    mp_guestports fresh = {.task = task};
    for (uint32_t i = 0; i < MP_IPC_MAX_PORTS; ++i) {
        uint32_t name = first + 0x100u*i;
        if (name == task->self.name || name == task->reply.name) return 0;
        fresh.names[i] = (mp_darwinmsg_name_t){task->self.task, name, 0};
    }
    *p = fresh;
    return 1;
}

void mp_guestports_close(mp_guestports *p) {
    if (!p || !p->task) return;
    for (size_t i = 0; i < p->count; ++i)
        if (p->names[i].port)
            mp_ipc_destroy(p->task->bus, p->names[i].task, p->names[i].port);
    *p = (mp_guestports){0};
}

static mp_darwin_result result(mp_cpu *cpu, uint32_t code) {
    cpu->x[0] = code;
    return MP_DARWIN_RESUME;
}

static size_t find(const mp_guestports *p, uint64_t name) {
    for (size_t i = 0; i < p->count; ++i)
        if (p->names[i].name == name) return i;
    return p->count;
}

static mp_darwin_result allocate(mp_guestports *p, mp_cpu *cpu,
                                 mp_guestports_span span, void *ctx) {
    uint64_t addr = cpu->x[2];
    if ((cpu->x[1] != RIGHT_RECEIVE && cpu->x[1] != RIGHT_SET) || !addr || (addr & 3))
        return MP_DARWIN_UNSUPPORTED;
    if (p->count == MP_IPC_MAX_PORTS) return result(cpu, NO_SPACE);
    /* Borrow the entire write span first: no partial copyout, orphan
     * receive right or consumed bus ID on a failed write. */
    uint8_t *out = span(ctx, addr, 4, 1);
    if (!out) return MP_DARWIN_UNSUPPORTED;
    mp_darwinmsg_name_t *binding = &p->names[p->count];
    if (cpu->x[1] == RIGHT_RECEIVE) {
        mp_ipc_status_t rc = mp_ipc_create(p->task->bus, binding->task,
                                            QUEUE_DEPTH, &binding->port);
        if (rc == MP_IPC_LIMIT) return result(cpu, RESOURCE_SHORTAGE);
        if (rc != MP_IPC_OK) return MP_DARWIN_INVALID;
    }
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(binding->name >> (8*i));
    ++p->count;
    return result(cpu, 0);
}

static mp_darwin_result insert(mp_guestports *p, mp_cpu *cpu) {
    if (cpu->x[1] != cpu->x[2] || cpu->x[3] != MAKE_SEND)
        return MP_DARWIN_UNSUPPORTED;
    size_t i = find(p, cpu->x[1]);
    /* This single-grant bus cannot faithfully count a second MAKE_SEND. */
    if (i == p->count || !p->names[i].port || p->made_send[i]) return MP_DARWIN_UNSUPPORTED;
    const mp_darwinmsg_name_t *b = &p->names[i];
    mp_ipc_status_t rc = mp_ipc_grant_send(p->task->bus, b->task, b->port, b->task);
    if (rc == MP_IPC_LIMIT) return result(cpu, RESOURCE_SHORTAGE);
    if (rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
    p->made_send[i] = 1;
    return result(cpu, 0);
}

/* Move changes only membership. No packet, grant or alias is transferred
 * to the set. A failed move must leave a pending message in the old set. */
static mp_darwin_result move_member(mp_guestports *p, mp_cpu *cpu) {
    const uint64_t member = cpu->x[1], after = cpu->x[2];
    if (member > UINT32_MAX || after > UINT32_MAX) return MP_DARWIN_UNSUPPORTED;
    if (!member || member == UINT32_MAX || after == UINT32_MAX)
        return result(cpu, INVALID_RIGHT);
    size_t i = find(p, member);
    if (i == p->count) return MP_DARWIN_UNSUPPORTED;
    const mp_darwinmsg_name_t *b = &p->names[i];
    if (!b->port) return result(cpu, INVALID_RIGHT);
    mp_ipc_status_t rc = mp_ipc_receive_ready(p->task->bus, b->task, b->port);
    if (rc == MP_IPC_NO_PORT) return result(cpu, INVALID_NAME);
    if (rc != MP_IPC_EMPTY && rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
    if (after) {
        size_t set = find(p, after);
        if (set == p->count) return MP_DARWIN_UNSUPPORTED;
        if (p->names[set].port) return result(cpu, INVALID_RIGHT);
    } else if (!p->member_of[i]) {
        return result(cpu, NOT_IN_SET);
    }
    p->member_of[i] = (uint32_t)after;
    return result(cpu, 0);
}

static size_t ready_member(const mp_guestports *p, size_t set) {
    for (size_t offset = 0; offset < p->count; ++offset) {
        size_t i = (p->next_member[set] + offset) % p->count;
        if (p->member_of[i] != p->names[set].name) continue;
        const mp_darwinmsg_name_t *b = &p->names[i];
        if (mp_ipc_receive_ready(p->task->bus, b->task, b->port) == MP_IPC_OK)
            return i;
    }
    return p->count;
}

static uint64_t le64(const uint8_t *bytes) {
    uint64_t value = 0;
    for (unsigned i = 0; i < 8; ++i) value |= (uint64_t)bytes[i] << (8*i);
    return value;
}

static mp_darwin_result message(mp_guestports *p, mp_cpu *cpu,
                                mp_guestports_span span, void *ctx) {
    const uint64_t *x = cpu->x;
    const int sending = x[1] == SEND_NOW;
    /* Only nonblocking, non-vector, single-direction calls. Require zero
     * in every unused word/half-word, including descriptors and priority. */
    if (!x[0] || (x[0] & 3) || x[7]) return MP_DARWIN_UNSUPPORTED;
    if (sending) {
        if ((uint32_t)x[2] != MP_DARWINMSG_COPY_SEND || (x[3] >> 32) ||
            (uint32_t)x[4] || x[5] || x[6]) return MP_DARWIN_UNSUPPORTED;
    } else if (x[1] != RECV_NOW || x[2] || x[3] || x[4] || (uint32_t)x[5]) {
        return MP_DARWIN_UNSUPPORTED;
    }
    const uint64_t size = sending ? x[2] >> 32 : x[6];
    if (size < MP_DARWINMSG_HEADER + (sending ? 0u : MP_DARWINMSG_TRAILER) ||
        size > (sending ? MP_DARWINMSG_MAX_SEND : MP_GUESTDATA_CAPACITY) ||
        (size & 3) || size-1 > UINT64_MAX-x[0]) return MP_DARWIN_UNSUPPORTED;
    size_t i = find(p, sending ? x[3] : x[5] >> 32);
    if (i == p->count) return MP_DARWIN_UNSUPPORTED;
    const mp_darwinmsg_name_t *b = &p->names[i];
    const size_t n = (size_t)size;
    uint8_t *bytes = span(ctx, x[0], n, !sending);
    if (!bytes) return MP_DARWIN_UNSUPPORTED;
    /* Stage this exact window for the existing checked wire adapter. The
     * receive snapshot keeps bytes past the trailer unchanged. */
    mp_guestdata_t memory = {0};
    if (mp_guestdata_add(&memory, x[0], n, sending ? MP_GUESTDATA_RO : MP_GUESTDATA_RW,
                         bytes) != MP_GUESTDATA_OK) return MP_DARWIN_INVALID;
    if (sending) {
        if (le64(bytes) != x[2] || le64(bytes+8) != x[3] || le64(bytes+16) != x[4])
            return MP_DARWIN_UNSUPPORTED;
        if (!p->made_send[i]) return result(cpu, SEND_INVALID_DEST);
        mp_ipc_status_t rc = mp_darwinmsg_send(p->task->bus, &memory, b->task, b,
                                                x[0], size, MP_DARWINMSG_SEND);
        if (rc == MP_IPC_FULL) return result(cpu, SEND_TIMED_OUT);
        if (rc == MP_IPC_DENIED || rc == MP_IPC_NO_PORT)
            return result(cpu, SEND_INVALID_DEST);
        if (rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
    } else {
        const size_t dest = i;
        if (!b->port) {
            i = ready_member(p, dest);
            if (i == p->count) return result(cpu, RCV_TIMED_OUT);
            b = &p->names[i]; /* export the member's local name, not the set */
        }
        mp_ipc_status_t rc = mp_darwinmsg_receive(p->task->bus, &memory, b->task, b,
                                                  x[0], size, b->name, MP_DARWINMSG_RECEIVE);
        if (rc == MP_IPC_EMPTY) return result(cpu, RCV_TIMED_OUT);
        if (rc == MP_IPC_DENIED || rc == MP_IPC_NO_PORT)
            return result(cpu, RCV_INVALID_NAME);
        if (rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
        /* The destination and this exact source window have already been
         * validated, and the task is serialized throughout. */
        if (mp_guestdata_read(&memory, x[0], bytes, n) != MP_GUESTDATA_OK)
            return MP_DARWIN_INVALID;
        if (dest != i) p->next_member[dest] = (uint8_t)((i + 1) % p->count);
    }
    return result(cpu, 0);
}

mp_darwin_result mp_guestports_handle(mp_guestports *p, uint32_t caller,
                                      mp_cpu *cpu, mp_cpu_stop stop,
                                      mp_cpu_access fetch, mp_guestports_span span,
                                      void *ctx, mp_darwin_trap *trap) {
    if (!p || !p->task || !p->task->bus || !span || !p->task->self.port ||
        !p->task->reply.port || caller != p->task->self.task ||
        !mp_darwin_decode(cpu, stop, fetch, ctx, trap)) return MP_DARWIN_INVALID;
    const mp_guestinit *t = p->task;
    if (trap->raw_x16 == MP_GUESTPORTS_MSG2) return message(p, cpu, span, ctx);
    /* An alias alone is not proof of authority. Neither task_self nor
     * right creation may silently restore a revoked task grant. */
    if (mp_ipc_check_send(t->bus, t->kernel, t->self.port, caller) != MP_IPC_OK)
        return MP_DARWIN_UNSUPPORTED;
    if (trap->raw_x16 == MP_GUESTINIT_TASK_SELF) return result(cpu, t->self.name);
    if (cpu->x[0] != t->self.name) return MP_DARWIN_UNSUPPORTED;
    if (trap->raw_x16 == MP_GUESTPORTS_ALLOCATE) return allocate(p, cpu, span, ctx);
    if (trap->raw_x16 == MP_GUESTPORTS_MOVE) return move_member(p, cpu);
    if (trap->raw_x16 == MP_GUESTPORTS_INSERT) return insert(p, cpu);
    return MP_DARWIN_UNSUPPORTED;
}
