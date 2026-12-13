#include "mp_darwinmsg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "receive:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define ADDR UINT64_C(0x400001004)
static mp_ipc_t bus;
static mp_guestdata_t source, dest;
static mp_darwinmsg_name_t sender = {33, 0x42, 0}, receiver = {44, 0x1abc, 0};

/* Separate guest tasks intentionally use the same virtual address. */
static const uint8_t request[] = {
    19,0,0,0,   28,0,0,0,   0x42,0,0,0,    0,0,0,0,   0,0,0,0,
    1,2,3,0xff, 'p',0,'g',7
};
static const uint8_t expected[] = {
    0,17,0,0,   28,0,0,0,   0,0,0,0,   0xbc,0x1a,0,0,   0,0,0,0,
    1,2,3,0xff, 'p',0,'g',7,   0,0,0,0,   8,0,0,0
};

static void map(uint64_t address, size_t n, mp_guestdata_mode_t mode) {
    uint8_t guard[MP_GUESTDATA_CAPACITY];
    memset(guard, 0xa5, sizeof guard);
    mp_guestdata_init(&dest);
    CHECK(mp_guestdata_add(&dest, address, n, mode, guard) == MP_GUESTDATA_OK);
}

static void refuse(mp_ipc_status_t code, uint32_t task, const mp_darwinmsg_name_t *binding,
                   uint64_t addr, uint64_t capacity, uint64_t name, uint64_t opts) {
    static uint8_t before[sizeof bus], guard[sizeof dest];
    memcpy(before, &bus, sizeof bus);
    memcpy(guard, &dest, sizeof dest);
    CHECK(mp_darwinmsg_receive(&bus, &dest, task, binding, addr, capacity, name, opts) == code);
    CHECK(!memcmp(&bus, before, sizeof bus) && !memcmp(&dest, guard, sizeof dest));
}

static mp_ipc_status_t take(uint64_t address, size_t capacity) {
    return mp_darwinmsg_receive(&bus, &dest, receiver.task, &receiver,
                                address, capacity, receiver.name, 2);
}

static void roundtrip(void) {
    mp_guestdata_init(&source);
    CHECK(mp_guestdata_add(&source, ADDR, sizeof request, MP_GUESTDATA_RO, request) == MP_GUESTDATA_OK);
    CHECK(mp_darwinmsg_send(&bus, &source, sender.task, &sender, ADDR, sizeof request, 1) == MP_IPC_OK);
    map(ADDR-4, 48, MP_GUESTDATA_RW);
    const uint32_t task = receiver.task;
    const uint64_t name = receiver.name;
    refuse(MP_IPC_INVALID, task, NULL, ADDR, 40, name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name, UINT64_C(0x100000002));
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name, 3);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name + (UINT64_C(1)<<32), 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, UINT32_MAX, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, 0, 2);
    refuse(MP_IPC_DENIED, task, &receiver, ADDR, 40, sender.name, 2);
    refuse(MP_IPC_DENIED, task, &receiver, ADDR, 40, receiver.port, 2);
    refuse(MP_IPC_DENIED, sender.task, &receiver, ADDR, 40, name, 2);
    refuse(MP_IPC_DENIED, sender.task, &sender, ADDR, 40, sender.name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR+1, 40, name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, UINT64_MAX-31, 40, name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 0, name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 37, name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, UINT64_C(0x100000028), name, 2);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 48, name, 2);
    for (size_t n = 4; n < sizeof expected; n += 4)
        refuse(MP_IPC_TOO_SMALL, task, &receiver, ADDR, n, name, 2);

    map(ADDR, 40, MP_GUESTDATA_RO);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name, 2);
    map(ADDR, 40, MP_GUESTDATA_RX);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name, 2);
    map(ADDR, 32, MP_GUESTDATA_RW);
    CHECK(mp_guestdata_add(&dest, ADDR+32, 8, MP_GUESTDATA_RW, NULL) == MP_GUESTDATA_OK);
    refuse(MP_IPC_INVALID, task, &receiver, ADDR, 40, name, 2);

    /* The original packet is still first. Check both sides and unused room. */
    map(ADDR-4, 48, MP_GUESTDATA_RW);
    CHECK(take(ADDR, 40) == MP_IPC_OK);
    uint8_t actual[48], want[48];
    memset(want, 0xa5, sizeof want);
    memcpy(want+4, expected, sizeof expected);
    CHECK(mp_guestdata_read(&dest, ADDR-4, actual, sizeof actual) == MP_GUESTDATA_OK);
    CHECK(!memcmp(actual, want, sizeof actual));
    refuse(MP_IPC_EMPTY, task, &receiver, ADDR, 40, name, 2);
}

static void queue_edges(void) {
    uint8_t payload[MP_IPC_MAX_PAYLOAD];
    for (size_t i = 0; i < sizeof payload; ++i) payload[i] = (uint8_t)(i+1);
    const size_t sizes[] = {0,1,2,3,5,255};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; ++i) {
        /* Raw bus injection exercises malformed packets unreachable via send. */
        CHECK(mp_ipc_send(&bus, sender.task, sender.port, payload, sizes[i]) == MP_IPC_OK);
        refuse(MP_IPC_INVALID, receiver.task, &receiver, ADDR, 40, receiver.name, 2);
        size_t got;
        uint8_t raw[MP_IPC_MAX_PAYLOAD];
        CHECK(mp_ipc_receive(&bus, receiver.task, receiver.port, raw,
                             sizeof raw, &got, NULL) == MP_IPC_OK);
        CHECK(got == sizes[i] && !memcmp(raw, payload, got));
    }
    CHECK(mp_ipc_send(&bus, sender.task, sender.port, payload, 4) == MP_IPC_OK);
    CHECK(mp_ipc_send(&bus, sender.task, sender.port, payload, sizeof payload) == MP_IPC_OK);
    CHECK(mp_ipc_task_exit(&bus, sender.task) == MP_IPC_OK);
    uint8_t raw[284];
    CHECK(take(ADDR, 32) == MP_IPC_OK);
    CHECK(mp_guestdata_read(&dest, ADDR, raw, 32) == MP_GUESTDATA_OK);
    CHECK(raw[4] == 24 && !memcmp(raw+20, payload, 4) && raw[28] == 8);

    const uint64_t high = UINT64_MAX - 283;
    map(high, sizeof raw, MP_GUESTDATA_RW);
    refuse(MP_IPC_TOO_SMALL, receiver.task, &receiver, high, 280, receiver.name, 2);
    CHECK(take(high, sizeof raw) == MP_IPC_OK);
    CHECK(mp_guestdata_read(&dest, high, raw, sizeof raw) == MP_GUESTDATA_OK);
    CHECK(raw[4] == 20 && raw[5] == 1 && !memcmp(raw+20, payload, sizeof payload));
    CHECK(!memcmp(raw+276, expected+28, 8));
    CHECK(mp_ipc_destroy(&bus, receiver.task, receiver.port) == MP_IPC_OK);
    refuse(MP_IPC_NO_PORT, receiver.task, &receiver, high, 284, receiver.name, 2);
}

int main(void) {
    mp_ipc_init(&bus);
    CHECK(mp_ipc_create(&bus, receiver.task, 2, &receiver.port) == MP_IPC_OK);
    sender.port = receiver.port;
    CHECK(mp_ipc_grant_send(&bus, receiver.task, receiver.port, sender.task) == MP_IPC_OK);
    roundtrip();
    queue_edges();
    printf("PASS: inline receive, reversed names, trailer, FIFO, atomic retry; %zu-byte bus snapshot\n",
           sizeof bus);
    return 0;
}
