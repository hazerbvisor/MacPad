#include "mp_guestports.h"

/* Guest wire values; these are neither host constants nor host ports. */
enum {
    RIGHT_RECEIVE = 1, RIGHT_SET = 3, MAKE_SEND = 20, QUEUE_DEPTH = 5,
    NO_SPACE = 3, RESOURCE_SHORTAGE = 6, NOT_IN_SET = 12, INVALID_NAME = 15,
    INVALID_RIGHT = 17,
    SEND_INVALID_DEST = 0x10000003, SEND_TIMED_OUT = 0x10000004,
    RCV_INVALID_NAME = 0x10004002, RCV_TIMED_OUT = 0x10004003,
    BOOTSTRAP_INHERITED = 1, BOOTSTRAP_EMPTY = 2, TASK_BOOTSTRAP_PORT = 4,
    TASK_GET_SPECIAL_PORT = 3409, MAKE_SEND_ONCE = 21, PORT_SEND_ONCE = 18,
    PORT_SEND = 17
};
#define SEND_NOW UINT64_C(0x400000011) /* MQ_CALL | SEND_MSG | SEND_TIMEOUT */
#define RECV_NOW UINT64_C(0x102)       /* RCV_MSG | RCV_TIMEOUT */
#define KOBJECT_RPC UINT64_C(0x200000003) /* KOBJECT_CALL | SEND_MSG | RCV_MSG */

static int in_range(uint32_t name, uint32_t first, uint32_t count) {
    return name >= first && !((name-first) & 0xffu) && (name-first)/0x100u < count;
}

int mp_guestports_open_range(mp_guestports *p, mp_guestinit *task,
                             uint32_t first, uint32_t limit) {
    if (!p || !task || !task->bus || !first || !limit ||
        first + (uint64_t)(limit-1)*0x100u >= UINT32_MAX ||
        in_range(task->self.name, first, limit) || in_range(task->reply.name, first, limit))
        return 0;
    *p = (mp_guestports){.task=task, .first=first, .limit=limit};
    return 1;
}

int mp_guestports_open(mp_guestports *p, mp_guestinit *task, uint32_t first) {
    return mp_guestports_open_range(p, task, first, MP_IPC_MAX_PORTS);
}

/* A link is not a port. Deleting it cannot delete the peer's mailbox.
 * A retired alias remains reserved even when its service no longer exists. */
static void unlink_sender(mp_guestports *client) {
    mp_guestports *service = client->receiver;
    if (!service) return;
    if (client->remote_refs)
        mp_ipc_revoke_send(service->task->bus, service->task->self.task,
                           client->remote.port, client->remote.task);
    service->sender = NULL;
    client->receiver = NULL;
}

void mp_guestports_close(mp_guestports *p) {
    if (!p || !p->task) return;
    unlink_sender(p);
    if (p->sender) unlink_sender(p->sender);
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
    if (p->issued == p->limit) return result(cpu, NO_SPACE);
    size_t i = 0;
    while (i < p->count && (!p->closed[i] || p->refs[i])) ++i;
    if (i == MP_IPC_MAX_PORTS) return result(cpu, NO_SPACE);
    /* Borrow the entire write span first: no partial copyout, orphan
     * receive right or consumed bus ID on a failed write. */
    uint8_t *out = span(ctx, addr, 4, 1);
    if (!out) return MP_DARWIN_UNSUPPORTED;
    mp_darwinmsg_name_t fresh = {p->task->self.task, p->first + 0x100u*p->issued, 0};
    if (cpu->x[1] == RIGHT_RECEIVE) {
        mp_ipc_status_t rc = mp_ipc_create(p->task->bus, fresh.task, QUEUE_DEPTH, &fresh.port);
        if (rc == MP_IPC_LIMIT) return result(cpu, RESOURCE_SHORTAGE);
        if (rc != MP_IPC_OK) return MP_DARWIN_INVALID;
    }
    for (unsigned j = 0; j < 4; ++j) out[j] = (uint8_t)(fresh.name >> (8*j));
    p->names[i] = fresh;
    p->closed[i] = 0;
    ++p->issued;
    if (i == p->count) ++p->count;
    return result(cpu, 0);
}

static int live_send(const mp_guestports *p, const mp_darwinmsg_name_t *b) {
    return mp_ipc_check_send(p->task->bus, b->task, b->port, b->task) == MP_IPC_OK;
}

static int started(const mp_guestports *p) {
    if (!p || !p->task || !p->task->bus) return 0;
    const mp_guestinit *t = p->task;
    mp_ipc_status_t reply = mp_ipc_receive_ready(t->bus, t->self.task, t->reply.port);
    return (reply == MP_IPC_EMPTY || reply == MP_IPC_OK) &&
           mp_ipc_check_send(t->bus, t->kernel, t->self.port, t->self.task) == MP_IPC_OK;
}

static int bind_remote(mp_guestports *client, uint32_t alias,
                       mp_guestports *service, uint32_t receive_name, int inherited) {
    if (!started(client) || !started(service) || service->sender || client->remote.name ||
        client->task->bus != service->task->bus || client->task->kernel != service->task->kernel ||
        client->task->self.task == service->task->self.task || !alias || alias == UINT32_MAX ||
        alias == client->task->self.name || alias == client->task->reply.name ||
        in_range(alias, client->first, client->limit)) return 0;
    size_t i = find(service, receive_name);
    if (i == service->count || !service->refs[i] || !service->names[i].port ||
        !live_send(service, &service->names[i])) return 0;
    const mp_darwinmsg_name_t *b = &service->names[i];
    const uint32_t sender = client->task->self.task;
    mp_ipc_t *bus = service->task->bus;
    /* Do not adopt somebody else's prior grant. No checks can fail after
     * the single bus mutation, so failures cannot leave an orphan grant. */
    if (mp_ipc_check_send(bus, b->task, b->port, sender) != MP_IPC_DENIED ||
        (!inherited && mp_ipc_grant_send(bus, b->task, b->port, sender) != MP_IPC_OK))
        return 0;
    client->remote = (mp_darwinmsg_name_t){sender, alias, b->port};
    client->remote_refs = inherited ? 0 : 1;
    client->receiver = service;
    service->sender = client;
    return 1;
}

int mp_guestports_bind_send(mp_guestports *client, uint32_t alias,
                            mp_guestports *service, uint32_t receive_name) {
    return bind_remote(client, alias, service, receive_name, 0);
}

int mp_guestports_inherit_bootstrap(mp_guestports *client, uint32_t alias,
                                    mp_guestports *service, uint32_t receive_name) {
    if (!client || client->bootstrap) return 0;
    if (service) {
        if (!bind_remote(client, alias, service, receive_name, 1)) return 0;
        client->bootstrap = BOOTSTRAP_INHERITED;
    } else {
        if (alias || receive_name || !started(client)) return 0;
        client->bootstrap = BOOTSTRAP_EMPTY;
    }
    return 1;
}

static int remote_live(const mp_guestports *p) {
    return p->receiver && p->remote_refs &&
        mp_ipc_check_send(p->task->bus, p->receiver->task->self.task,
                          p->remote.port, p->remote.task) == MP_IPC_OK;
}

static mp_darwin_result insert(mp_guestports *p, mp_cpu *cpu) {
    const uint64_t how = cpu->x[3];
    if (cpu->x[1] != cpu->x[2] || (how != MAKE_SEND && how != MP_DARWINMSG_COPY_SEND))
        return MP_DARWIN_UNSUPPORTED;
    if (p->remote.name && cpu->x[1] == p->remote.name) {
        if (how != MP_DARWINMSG_COPY_SEND || p->remote_refs == UINT8_MAX || !remote_live(p))
            return MP_DARWIN_UNSUPPORTED;
        ++p->remote_refs;
        return result(cpu, 0);
    }
    size_t i = find(p, cpu->x[1]);
    if (i == p->count || !p->names[i].port || p->refs[i] == UINT8_MAX)
        return MP_DARWIN_UNSUPPORTED;
    const mp_darwinmsg_name_t *b = &p->names[i];
    /* A new reference is not a new bus grant. Never restore a revoked
     * right through COPY_SEND or a repeated MAKE_SEND. */
    if (p->refs[i]) {
        if (!live_send(p, b)) return MP_DARWIN_UNSUPPORTED;
    } else {
        if (how != MAKE_SEND) return MP_DARWIN_UNSUPPORTED;
        mp_ipc_status_t rc = mp_ipc_grant_send(p->task->bus, b->task, b->port, b->task);
        if (rc == MP_IPC_LIMIT) return result(cpu, RESOURCE_SHORTAGE);
        if (rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
    }
    ++p->refs[i];
    return result(cpu, 0);
}

/* launchd's service reset: drop the receiver, then drop the resulting
 * dead name. No notifications or transfer of the receive right. */
static mp_darwin_result release(mp_guestports *p, mp_cpu *cpu, int receive) {
    const uint64_t name = cpu->x[1];
    if (name > UINT32_MAX || (receive && (cpu->x[2] != RIGHT_RECEIVE ||
        (cpu->x[3] != UINT32_MAX && cpu->x[3] != UINT64_MAX))))
        return MP_DARWIN_UNSUPPORTED;
    if (!name || name == UINT32_MAX) return result(cpu, receive ? INVALID_NAME : 0);
    if (name == p->remote.name) {
        if (!p->remote_refs) return result(cpu, INVALID_NAME);
        if (receive) return result(cpu, INVALID_RIGHT); /* never owns this queue */
        if (p->receiver && !remote_live(p)) return MP_DARWIN_UNSUPPORTED;
        if (p->receiver && p->remote_refs == 1) {
            if (p->bootstrap == BOOTSTRAP_INHERITED) {
                /* Only the task's retained bootstrap source survives. */
                if (mp_ipc_revoke_send(p->task->bus, p->receiver->task->self.task,
                                       p->remote.port, p->remote.task) != MP_IPC_OK)
                    return MP_DARWIN_UNSUPPORTED;
            } else {
                unlink_sender(p);
            }
        }
        --p->remote_refs;
        return result(cpu, 0);
    }
    size_t i = find(p, name);
    if (i == p->count)
        return in_range((uint32_t)name, p->first, p->issued) ?
            result(cpu, INVALID_NAME) : MP_DARWIN_UNSUPPORTED;
    if (p->closed[i]) {
        if (!p->refs[i]) return result(cpu, INVALID_NAME);
        if (receive) return result(cpu, INVALID_RIGHT);
        --p->refs[i];
        return result(cpu, 0);
    }
    mp_darwinmsg_name_t *b = &p->names[i];
    if (!b->port) return MP_DARWIN_UNSUPPORTED; /* no set destruction */
    if (p->refs[i] && !live_send(p, b)) return MP_DARWIN_UNSUPPORTED;
    if (receive) {
        if (mp_ipc_destroy(p->task->bus, b->task, b->port) != MP_IPC_OK)
            return MP_DARWIN_UNSUPPORTED;
        if (p->sender && p->sender->remote.port == b->port) unlink_sender(p->sender);
        b->port = 0;
        p->member_of[i] = 0;
        p->closed[i] = 1; /* any send refs now denote a dead name */
    } else {
        if (!p->refs[i]) return result(cpu, INVALID_RIGHT);
        if (p->refs[i] == 1 &&
            mp_ipc_revoke_send(p->task->bus, b->task, b->port, b->task) != MP_IPC_OK)
            return MP_DARWIN_UNSUPPORTED;
        --p->refs[i];
    }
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
        if (p->closed[set] || p->names[set].port) return result(cpu, INVALID_RIGHT);
    } else if (!p->member_of[i]) {
        return result(cpu, NOT_IN_SET);
    }
    p->member_of[i] = (uint32_t)after;
    if (after && after == p->events.set && rc == MP_IPC_OK) p->events.armed = 1;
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

int mp_guestports_enable_events(mp_guestports *p, uint32_t fd) {
    if (!p || !p->task || !p->task->bus || p->events.fd || fd < 3 || fd > INT32_MAX)
        return 0;
    p->events.fd = fd;
    return 1;
}

static mp_darwin_result bsd(mp_cpu *cpu, uint32_t value, int error) {
    const uint32_t carry = UINT32_C(0x20000000);
    cpu->x[0] = value;
    cpu->x[1] = 0;
    cpu->nzcv = (cpu->nzcv & ~carry) | (error ? carry : 0);
    return MP_DARWIN_RESUME;
}

static void store64(uint8_t *dst, uint64_t x) {
    for (unsigned i = 0; i < 8; ++i) dst[i] = (uint8_t)(x >> (i * 8));
}

/* ARM64 legacy kevent is four LE64 lanes. The second packs filter, flags
 * and fflags. Never use the host's struct layout or dereference udata. */
static mp_darwin_result events(mp_guestports *p, mp_cpu *cpu,
                               mp_guestports_span span, void *ctx) {
    enum {
        EVENT_SIZE = 32, POLL_MAX = 100, NO_ENTRY = 2, BAD_FD = 9, TOO_MANY = 24,
        MACHPORT = 0xfff8, ADD_CLEAR_RECEIPT = 0x61, DEL_CLEAR_RECEIPT = 0x62,
        ERROR_FLAG = 0x4000
    };
    const uint64_t *x = cpu->x;
    mp_guestports_events *q = &p->events;
    if (!q->fd) return MP_DARWIN_UNSUPPORTED;
    if (x[16] == MP_GUESTPORTS_KQUEUE) {
        if (q->active) return bsd(cpu, TOO_MANY, 1);
        q->active = 1;
        return bsd(cpu, q->fd, 0);
    }
    if (x[0] > INT32_MAX) return MP_DARWIN_UNSUPPORTED;
    if (!q->active || x[0] != q->fd) return bsd(cpu, BAD_FD, 1);
    if (x[16] == MP_GUESTPORTS_CLOSE) {
        *q = (mp_guestports_events){ .fd = q->fd };
        return bsd(cpu, 0, 0);
    }
    if (!x[3] || (x[3] & 3) || !x[4] || x[4] > POLL_MAX ||
        x[3] > UINT64_MAX - (EVENT_SIZE*x[4]-1)) return MP_DARWIN_UNSUPPORTED;
    const uint64_t add = MACHPORT | ((uint64_t)ADD_CLEAR_RECEIPT << 16);
    const uint64_t del = MACHPORT | ((uint64_t)DEL_CLEAR_RECEIPT << 16);
    if (x[2] == 1) {
        /* EV_RECEIPT is immediate even with a null timeout. Parse before
         * copyout: launchd passes a single buffer in both directions. */
        if (!x[1] || (x[1] & 3) || x[1] > UINT64_MAX - (EVENT_SIZE-1) ||
            x[4] != 1 || x[5]) return MP_DARWIN_UNSUPPORTED;
        const uint8_t *in = span(ctx, x[1], EVENT_SIZE, 0);
        if (!in) return MP_DARWIN_UNSUPPORTED;
        const uint64_t id = le64(in), flags = le64(in+8), cookie = le64(in+24);
        size_t set = find(p, id);
        if ((flags != add && flags != del) || le64(in+16) || set == p->count ||
            p->closed[set] || p->names[set].port || (flags == add && q->set && q->set != id))
            return MP_DARWIN_UNSUPPORTED;
        uint8_t *out = span(ctx, x[3], EVENT_SIZE, 1);
        if (!out) return MP_DARWIN_UNSUPPORTED;
        const int absent = flags == del && q->set != id;
        if (flags == add) {
            q->set = (uint32_t)id;
            q->cookie = cookie;
            q->armed = 1;
        } else if (!absent) {
            q->set = 0;
            q->cookie = 0;
            q->armed = 0;
        }
        store64(out, id);
        store64(out+8, flags | ((uint64_t)ERROR_FLAG << 16));
        store64(out+16, absent ? NO_ENTRY : 0);
        store64(out+24, cookie);
        return bsd(cpu, 1, 0);
    }
    /* No change list, and exactly a non-null zero timespec. A null
     * timeout means a blocking wait and must never masquerade as a poll. */
    if (x[1] || x[2] || !x[5] || (x[5] & 7) || x[5] > UINT64_MAX - 15)
        return MP_DARWIN_UNSUPPORTED;
    const uint8_t *ts = span(ctx, x[5], 16, 0);
    if (!ts || le64(ts) || le64(ts+8)) return MP_DARWIN_UNSUPPORTED;
    uint8_t *out = span(ctx, x[3], EVENT_SIZE*(size_t)x[4], 1);
    if (!out) return MP_DARWIN_UNSUPPORTED;
    if (!q->set || !q->armed) return bsd(cpu, 0, 0);
    size_t set = find(p, q->set);
    if (set == p->count || p->closed[set] || p->names[set].port) return MP_DARWIN_INVALID;
    size_t i = ready_member(p, set);
    if (i == p->count) return bsd(cpu, 0, 0);
    store64(out, q->set);
    store64(out+8, add);
    store64(out+16, p->names[i].name);
    store64(out+24, q->cookie);
    q->armed = 0; /* EV_CLEAR: observe, never consume or rotate the FIFO. */
    return bsd(cpu, 1, 0);
}

/* task.defs routine 3409: fixed little-endian Request, then a single
 * send-right descriptor in Reply (3409+100). No arbitrary kobject calls.
 * Combined call into self's empty owned reply queue only; the private
 * kernel consumes the send-once reply in this same serialized operation.
 * This does not add transferable rights to ordinary guest messages. */
static mp_darwin_result bootstrap_get(mp_guestports *p, mp_cpu *cpu,
                                      mp_guestports_span span, void *ctx) {
    enum { REQUEST = 36, REPLY = 40, TOTAL = REPLY + MP_DARWINMSG_TRAILER };
    const mp_guestinit *t = p->task;
    const uint64_t *x = cpu->x;
    const uint64_t rq_bits = MP_DARWINMSG_COPY_SEND | (MAKE_SEND_ONCE << 8);
    const uint64_t nr = (uint64_t)t->reply.name << 32;
    if (!p->bootstrap || !x[0] || (x[0] & 3) || x[7] ||
        x[2] != (rq_bits | ((uint64_t)REQUEST << 32)) ||
        x[3] != (nr | t->self.name) || x[4] != ((uint64_t)TASK_GET_SPECIAL_PORT << 32) ||
        x[5] != nr || x[6] < TOTAL || x[6] > MP_GUESTDATA_CAPACITY ||
        (x[6] & 3) || x[6]-1 > UINT64_MAX-x[0] ||
        mp_ipc_check_send(t->bus, t->kernel, t->self.port, t->self.task) != MP_IPC_OK ||
        mp_ipc_receive_ready(t->bus, t->self.task, t->reply.port) != MP_IPC_EMPTY)
        return MP_DARWIN_UNSUPPORTED;
    uint8_t *out = span(ctx, x[0], (size_t)x[6], 1);
    if (!out || le64(out) != x[2] || le64(out+8) != x[3] || le64(out+16) != x[4] ||
        le64(out+24) != UINT64_C(0x0000000100000000) ||
        out[32] != TASK_BOOTSTRAP_PORT || out[33] || out[34] || out[35])
        return MP_DARWIN_UNSUPPORTED;
    uint32_t name = 0;
    if (p->bootstrap == BOOTSTRAP_INHERITED) {
        const mp_guestports *dst = p->receiver;
        if (!dst || p->remote_refs == UINT8_MAX) return MP_DARWIN_UNSUPPORTED;
        size_t i = 0;
        while (i < dst->count && dst->names[i].port != p->remote.port) ++i;
        if (i == dst->count || !dst->refs[i] || !live_send(dst, &dst->names[i]))
            return MP_DARWIN_UNSUPPORTED;
        if (p->remote_refs) {
            if (!remote_live(p)) return MP_DARWIN_UNSUPPORTED;
        } else {
            /* Not the sender's right until validated copyout. Don't adopt a
             * grant provided by another authority. No failure after grant. */
            uint32_t owner = dst->task->self.task;
            if (mp_ipc_check_send(t->bus, owner, p->remote.port, t->self.task) != MP_IPC_DENIED ||
                mp_ipc_grant_send(t->bus, owner, p->remote.port, t->self.task) != MP_IPC_OK)
                return MP_DARWIN_UNSUPPORTED;
        }
        ++p->remote_refs;
        name = p->remote.name;
    }
    store64(out, UINT64_C(0x80000000) | (PORT_SEND_ONCE << 8) | ((uint64_t)REPLY << 32));
    store64(out+8, nr);
    store64(out+16, (uint64_t)(TASK_GET_SPECIAL_PORT+100) << 32);
    store64(out+24, 1 | ((uint64_t)name << 32)); /* count, descriptor name */
    store64(out+32, (uint64_t)PORT_SEND << 48); /* pad, disposition, PORT_DESCRIPTOR=0 */
    store64(out+40, (uint64_t)MP_DARWINMSG_TRAILER << 32); /* format 0 */
    return result(cpu, 0);
}

static mp_darwin_result message(mp_guestports *p, mp_cpu *cpu,
                                mp_guestports_span span, void *ctx) {
    const uint64_t *x = cpu->x;
    if (x[1] == KOBJECT_RPC) return bootstrap_get(p, cpu, span, ctx);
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
    const uint32_t name = (uint32_t)(sending ? x[3] : x[5] >> 32);
    size_t i = find(p, name);
    const int remote = name && name == p->remote.name;
    if (!remote && i == p->count && !in_range(name, p->first, p->issued))
        return MP_DARWIN_UNSUPPORTED;
    const size_t n = (size_t)size;
    uint8_t *bytes = span(ctx, x[0], n, !sending);
    if (!bytes) return MP_DARWIN_UNSUPPORTED;
    /* Stage this exact window for the existing checked wire adapter. The
     * receive snapshot keeps bytes past the trailer unchanged. */
    mp_guestdata_t memory = {0};
    if (mp_guestdata_add(&memory, x[0], n, sending ? MP_GUESTDATA_RO : MP_GUESTDATA_RW,
                         bytes) != MP_GUESTDATA_OK) return MP_DARWIN_INVALID;
    if (sending && (le64(bytes) != x[2] || le64(bytes+8) != x[3] || le64(bytes+16) != x[4]))
        return MP_DARWIN_UNSUPPORTED;
    mp_guestports *dest_table = p;
    const mp_darwinmsg_name_t *b;
    if (remote) {
        if (!sending) return result(cpu, RCV_INVALID_NAME);
        if (!remote_live(p)) return result(cpu, SEND_INVALID_DEST);
        b = &p->remote;
        dest_table = p->receiver;
        for (i = 0; i < dest_table->count; ++i)
            if (dest_table->names[i].port == b->port) break;
        if (i == dest_table->count) return MP_DARWIN_INVALID;
    } else {
        if (i == p->count || p->closed[i])
            return result(cpu, sending ? SEND_INVALID_DEST : RCV_INVALID_NAME);
        b = &p->names[i];
        if (sending && !p->refs[i]) return result(cpu, SEND_INVALID_DEST);
    }
    if (sending) {
        mp_ipc_status_t rc = mp_darwinmsg_send(p->task->bus, &memory, b->task, b,
                                                x[0], size, MP_DARWINMSG_SEND);
        if (rc == MP_IPC_FULL) return result(cpu, SEND_TIMED_OUT);
        if (rc == MP_IPC_DENIED || rc == MP_IPC_NO_PORT)
            return result(cpu, SEND_INVALID_DEST);
        if (rc != MP_IPC_OK) return MP_DARWIN_UNSUPPORTED;
        if (dest_table->events.set && dest_table->events.set == dest_table->member_of[i])
            dest_table->events.armed = 1;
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
    if (trap->raw_x16 == MP_GUESTPORTS_KQUEUE || trap->raw_x16 == MP_GUESTPORTS_KEVENT ||
        trap->raw_x16 == MP_GUESTPORTS_CLOSE)
        return events(p, cpu, span, ctx);
    const mp_guestinit *t = p->task;
    if (trap->raw_x16 == MP_GUESTPORTS_MSG2) return message(p, cpu, span, ctx);
    /* An alias alone is not proof of authority. Neither task_self nor
     * right creation may silently restore a revoked task grant. */
    if (mp_ipc_check_send(t->bus, t->kernel, t->self.port, caller) != MP_IPC_OK)
        return MP_DARWIN_UNSUPPORTED;
    if (trap->raw_x16 == MP_GUESTINIT_TASK_SELF) return result(cpu, t->self.name);
    if (cpu->x[0] != t->self.name) return MP_DARWIN_UNSUPPORTED;
    if (trap->raw_x16 == MP_GUESTPORTS_ALLOCATE) return allocate(p, cpu, span, ctx);
    if (trap->raw_x16 == MP_GUESTPORTS_DEALLOC) return release(p, cpu, 0);
    if (trap->raw_x16 == MP_GUESTPORTS_MOD_REFS) return release(p, cpu, 1);
    if (trap->raw_x16 == MP_GUESTPORTS_MOVE) return move_member(p, cpu);
    if (trap->raw_x16 == MP_GUESTPORTS_INSERT) return insert(p, cpu);
    return MP_DARWIN_UNSUPPORTED;
}
