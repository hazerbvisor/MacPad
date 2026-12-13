#include "mp_ipc.h"
#ifdef NDEBUG
#error "Build IPC tests with assertions enabled."
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define OK(expr) assert((expr) == MP_IPC_OK)

static void test_ping_pong(void) {
    enum { A = 10, B = 29, C = 35 };
    mp_ipc_t bus;
    uint32_t inbox_a, inbox_b, sender = 0;
    size_t n = 99;
    char buf[4] = {0};
    char packet[] = "ping";
    mp_ipc_init(&bus);
    OK(mp_ipc_create(&bus, A, 2, &inbox_a));
    OK(mp_ipc_create(&bus, B, 2, &inbox_b));
    assert(inbox_a == 1 && inbox_b == 2);
    assert(mp_ipc_send(&bus, A, inbox_b, packet, 4) == MP_IPC_DENIED);
    assert(mp_ipc_send(&bus, B, inbox_b, packet, 4) == MP_IPC_DENIED);
    assert(mp_ipc_grant_send(&bus, C, inbox_b, C) == MP_IPC_DENIED);
    OK(mp_ipc_grant_send(&bus, B, inbox_b, A));
    OK(mp_ipc_grant_send(&bus, A, inbox_a, B));
    assert(mp_ipc_revoke_send(&bus, A, inbox_b, A) == MP_IPC_DENIED);
    OK(mp_ipc_send(&bus, A, inbox_b, packet, 4));
    packet[0] = 'X'; /* Queue owns its copy. */
    assert(mp_ipc_receive(&bus, A, inbox_b, buf, 4, &n, &sender) == MP_IPC_DENIED);
    assert(mp_ipc_receive(&bus, C, inbox_b, buf, 4, &n, &sender) == MP_IPC_DENIED);
    assert(n == 99 && !sender && !buf[0]);
    assert(mp_ipc_receive(&bus, B, inbox_b, buf, 3, &n, &sender) == MP_IPC_TOO_SMALL);
    assert(n == 4 && !sender && !buf[0]);
    OK(mp_ipc_receive(&bus, B, inbox_b, buf, 4, &n, &sender));
    assert(n == 4 && sender == A && memcmp(buf, "ping", 4) == 0);
    OK(mp_ipc_send(&bus, B, inbox_a, "pong", 4));
    OK(mp_ipc_receive(&bus, A, inbox_a, buf, 4, &n, &sender));
    assert(n == 4 && sender == B && memcmp(buf, "pong", 4) == 0);
    assert(mp_ipc_receive(&bus, A, inbox_a, buf, 4, &n, NULL) == MP_IPC_EMPTY);
    OK(mp_ipc_revoke_send(&bus, A, inbox_a, B));
    assert(mp_ipc_send(&bus, B, inbox_a, buf, 4) == MP_IPC_DENIED);
}

static void test_queue(void) {
    mp_ipc_t bus;
    mp_ipc_init(&bus);
    for (size_t depth = 1; depth <= MP_IPC_MAX_DEPTH; ++depth) {
        uint32_t port;
        OK(mp_ipc_create(&bus, 1, depth, &port));
        OK(mp_ipc_grant_send(&bus, 1, port, 2));
        for (size_t i = 0; i < depth; ++i)
            OK(mp_ipc_send(&bus, 2, port, &i, sizeof(i)));
        for (size_t i = 0; i < 200; ++i) {
            size_t value, size, next = i + depth;
            assert(mp_ipc_send(&bus, 2, port, NULL, 0) == MP_IPC_FULL);
            assert(mp_ipc_send(&bus, 3, port, NULL, 0) == MP_IPC_DENIED);
            OK(mp_ipc_receive(&bus, 1, port, &value, sizeof(value), &size, NULL));
            assert(value == i && size == sizeof(value));
            OK(mp_ipc_send(&bus, 2, port, &next, sizeof(next)));
        }
        assert(mp_ipc_destroy(&bus, 2, port) == MP_IPC_DENIED);
        OK(mp_ipc_destroy(&bus, 1, port));
        assert(mp_ipc_send(&bus, 2, port, NULL, 0) == MP_IPC_NO_PORT);
    }
}

static void test_limits(void) {
    mp_ipc_t bus;
    mp_ipc_init(&bus);
    uint32_t first = 99, id, sender;
    unsigned char data[MP_IPC_MAX_PAYLOAD] = {0}, out[MP_IPC_MAX_PAYLOAD];
    size_t size;
    assert(mp_ipc_create(&bus, 0, 1, &first) == MP_IPC_INVALID);
    assert(mp_ipc_create(&bus, 1, 0, &first) == MP_IPC_INVALID);
    assert(mp_ipc_create(&bus, 1, MP_IPC_MAX_DEPTH + 1, &first) == MP_IPC_INVALID);
    assert(mp_ipc_create(&bus, 1, SIZE_MAX, &first) == MP_IPC_INVALID);
    assert(mp_ipc_create(&bus, 1, 1, NULL) == MP_IPC_INVALID);
    assert(first == 99);
    OK(mp_ipc_create(&bus, 1, 1, &first));
    for (size_t i = 1; i < MP_IPC_MAX_PORTS; ++i)
        OK(mp_ipc_create(&bus, 2, 1, &id));
    assert(mp_ipc_create(&bus, 2, 1, &id) == MP_IPC_LIMIT);
    for (uint32_t i = 2; i < 2 + MP_IPC_MAX_SENDERS; ++i)
        OK(mp_ipc_grant_send(&bus, 1, first, i));
    OK(mp_ipc_grant_send(&bus, 1, first, 2)); /* Idempotent. */
    assert(mp_ipc_grant_send(&bus, 1, first, 90) == MP_IPC_LIMIT);
    assert(mp_ipc_grant_send(&bus, 1, first, 0) == MP_IPC_INVALID);
    assert(mp_ipc_send(&bus, 0, first, NULL, 0) == MP_IPC_INVALID);
    assert(mp_ipc_send(&bus, 2, first, data, SIZE_MAX) == MP_IPC_INVALID);
    assert(mp_ipc_send(&bus, 2, first, NULL, 1) == MP_IPC_INVALID);
    assert(mp_ipc_send(NULL, 2, first, NULL, 0) == MP_IPC_INVALID);
    assert(mp_ipc_receive(&bus, 1, first, NULL, 1, &size, NULL) == MP_IPC_INVALID);
    assert(mp_ipc_receive(&bus, 1, first, NULL, 0, NULL, NULL) == MP_IPC_INVALID);
    OK(mp_ipc_send(&bus, 2, first, NULL, 0));
    OK(mp_ipc_receive(&bus, 1, first, NULL, 0, &size, NULL));
    assert(size == 0);
    data[sizeof(data)-1] = 0xff;
    OK(mp_ipc_send(&bus, 2, first, data, sizeof(data)));
    OK(mp_ipc_task_exit(&bus, 2));
    assert(mp_ipc_send(&bus, 2, first, NULL, 0) == MP_IPC_DENIED);
    assert(mp_ipc_receive(&bus, 2, id, out, sizeof(out), &size, NULL) == MP_IPC_NO_PORT);
    OK(mp_ipc_receive(&bus, 1, first, out, sizeof(out), &size, &sender));
    assert(size == sizeof(data) && sender == 2 && memcmp(out, data, size) == 0);
    OK(mp_ipc_grant_send(&bus, 1, first, 90));
    uint32_t replacement;
    OK(mp_ipc_create(&bus, 4, 1, &replacement));
    assert(replacement > id);
    assert(mp_ipc_send(&bus, 90, replacement, NULL, 0) == MP_IPC_DENIED);
    bus.last_id = UINT32_MAX;
    assert(mp_ipc_create(&bus, 4, 1, &replacement) == MP_IPC_LIMIT);
}

int main(void) {
    test_ping_pong();
    test_queue();
    test_limits();
    puts("IPC: ping/pong, isolation, queue wrap, capacity and cleanup passed");
    return 0;
}
