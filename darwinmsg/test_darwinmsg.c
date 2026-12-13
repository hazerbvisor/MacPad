#include "mp_darwinmsg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "darwinmsg:%d: %s\n", __LINE__, #c); exit(1); \
} } while (0)
#define BASE UINT64_C(0x700000004)
enum { OWNER = 47, ALICE = 101, BOB = 102, NAME = 0x73ab };
/* Independent LE fixture: remote COPY_SEND, 32 bytes, local name 0x73ab,
 * no reply/voucher, ID with sign bit set, 8 opaque bytes including NUL. */
static const uint8_t fixture[] = {
    0x13, 0, 0, 0,  0x20, 0, 0, 0,  0xab, 0x73, 0, 0,
    0, 0, 0, 0,     0, 0, 0, 0,     0x04, 0x03, 0x02, 0x81,
    'M', 'P', 0, 7, 0xfe, 0x55, 0x11, 0x22
};
static mp_ipc_t bus;
static mp_guestdata_t guest;
static mp_darwinmsg_name_t alice, bob;

static void map(uint64_t base, const uint8_t *data, size_t size) {
    mp_guestdata_init(&guest);
    CHECK(mp_guestdata_add(&guest, base, size, MP_GUESTDATA_RW, data) == MP_GUESTDATA_OK);
}

static void word(size_t at, uint32_t v) {
    uint8_t w[4];
    for (unsigned i = 0; i < 4; ++i) w[i] = (uint8_t)(v >> (8 * i));
    CHECK(mp_guestdata_write(&guest, BASE + at, w, 4) == MP_GUESTDATA_OK);
}

static void attempt(uint32_t caller, const mp_darwinmsg_name_t *name, uint64_t addr,
                    uint64_t n, uint64_t opts, mp_ipc_status_t expected) {
    static uint8_t before[sizeof bus], snapshot[sizeof guest];
    memcpy(before, &bus, sizeof bus);
    memcpy(snapshot, &guest, sizeof guest);
    CHECK(mp_darwinmsg_send(&bus, &guest, caller, name, addr, n, opts) == expected);
    CHECK(!memcmp(snapshot, &guest, sizeof guest));
    if (expected != MP_IPC_OK) CHECK(!memcmp(before, &bus, sizeof bus));
}

static void receive(const mp_darwinmsg_name_t *binding, const uint8_t *original, size_t n) {
    uint8_t data[MP_IPC_MAX_PAYLOAD];
    size_t got;
    uint32_t sender;
    CHECK(mp_ipc_receive(&bus, OWNER, binding->port, data, sizeof data, &got, &sender) == MP_IPC_OK);
    CHECK(sender == binding->task && got == n - 20 && !memcmp(data, original + 20, got));
}

static void names_and_grants(void) {
    map(BASE, fixture, sizeof fixture);
    /* Two tasks can use the same numeric name for distinct destinations. */
    alice.task = ALICE;
    bob.task = BOB;
    alice.name = bob.name = NAME;
    CHECK(mp_ipc_create(&bus, OWNER, 1, &alice.port) == MP_IPC_OK);
    CHECK(mp_ipc_create(&bus, OWNER, 1, &bob.port) == MP_IPC_OK);
    CHECK(alice.port != bob.port && alice.port != NAME);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_DENIED);
    CHECK(mp_ipc_grant_send(&bus, OWNER, alice.port, ALICE) == MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&bus, OWNER, bob.port, BOB) == MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&bus, OWNER, bob.port, ALICE) == MP_IPC_OK);
    attempt(ALICE, &bob, BASE, 32, 1, MP_IPC_DENIED); /* Bus grant alone is insufficient. */
    word(8, alice.port);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_DENIED); /* Not a lookup by raw bus ID. */
    word(8, NAME);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_OK);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_FULL);
    attempt(BOB, &bob, BASE, 32, 1, MP_IPC_OK);
    word(20, 0);
    word(24, 0);
    receive(&bob, fixture, 32);
    receive(&alice, fixture, 32); /* Source mutation did not alter queued bytes. */
    map(BASE, fixture, sizeof fixture);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_OK); /* COPY_SEND retained the grant. */
    receive(&alice, fixture, 32);
    CHECK(mp_ipc_revoke_send(&bus, OWNER, bob.port, BOB) == MP_IPC_OK);
    attempt(BOB, &bob, BASE, 32, 1, MP_IPC_DENIED);
    CHECK(mp_ipc_destroy(&bus, OWNER, bob.port) == MP_IPC_OK);
    uint32_t replacement;
    CHECK(mp_ipc_create(&bus, OWNER, 1, &replacement) == MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&bus, OWNER, replacement, BOB) == MP_IPC_OK);
    attempt(BOB, &bob, BASE, 32, 1, MP_IPC_NO_PORT);
}

static void reject_headers(void) {
    map(BASE, fixture, sizeof fixture);
    CHECK(mp_darwinmsg_send(NULL, &guest, ALICE, &alice, BASE, 32, 1) == MP_IPC_INVALID);
    CHECK(mp_darwinmsg_send(&bus, NULL, ALICE, &alice, BASE, 32, 1) == MP_IPC_INVALID);
    attempt(0, &alice, BASE, 32, 1, MP_IPC_INVALID);
    attempt(ALICE, NULL, BASE, 32, 1, MP_IPC_INVALID);
    const mp_darwinmsg_name_t invalid[] = {
        {0, NAME, alice.port}, {ALICE, NAME, 0}, {ALICE, 0, alice.port},
        {ALICE, UINT32_MAX, alice.port}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i)
        attempt(ALICE, &invalid[i], BASE, 32, 1, MP_IPC_INVALID);
    for (unsigned i = 0; i < 64; ++i)
        attempt(ALICE, &alice, BASE, 32, UINT64_C(1) ^ (UINT64_C(1) << i), MP_IPC_INVALID);
    for (uint32_t remote = 0; remote < 32; ++remote) {
        if (remote == 19) continue;
        word(0, remote);
        attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
    }
    for (unsigned i = 5; i < 32; ++i) {
        word(0, 19 | (UINT32_C(1) << i)); /* complex, local, voucher and reserved bits */
        attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
    }
    word(0, 19);
    for (size_t at = 4; at <= 16; at += 4) {
        uint32_t saved = at == 4 ? 32 : at == 8 ? NAME : 0;
        word(at, UINT32_MAX);
        attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
        word(at, saved);
    }
    word(8, 0);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
    word(8, NAME);
    word(4, 28);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
}

static void boundaries(void) {
    for (size_t n = 1; n < sizeof fixture; ++n) {
        map(BASE, fixture, n);
        attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
        CHECK(mp_guestdata_add(&guest, BASE+n, sizeof fixture - n, MP_GUESTDATA_RO,
                               fixture+n) == MP_GUESTDATA_OK);
        attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_INVALID);
    }
    map(BASE+1, fixture, 32);
    attempt(ALICE, &alice, BASE+1, 32, 1, MP_IPC_INVALID);
    map(0, fixture, 32);
    attempt(ALICE, &alice, 0, 32, 1, MP_IPC_INVALID);
    map(UINT64_MAX-31, fixture, 32);
    attempt(ALICE, &alice, UINT64_MAX-27, 32, 1, MP_IPC_INVALID);
    attempt(ALICE, &alice, UINT64_MAX-31, 32, 1, MP_IPC_OK);
    receive(&alice, fixture, 32);

    uint8_t bytes[280];
    memcpy(bytes, fixture, sizeof fixture);
    for (size_t i = sizeof fixture; i < sizeof bytes; ++i) bytes[i] = (uint8_t)i;
    for (size_t n = 0; n <= sizeof bytes; ++n) {
        bytes[4] = (uint8_t)n;
        bytes[5] = (uint8_t)(n >> 8);
        map(BASE, bytes, sizeof bytes);
        int ok = n >= 24 && n <= 276 && n % 4 == 0;
        attempt(ALICE, &alice, BASE, n, 1, ok ? MP_IPC_OK : MP_IPC_INVALID);
        if (ok) receive(&alice, bytes, n);
    }
    map(BASE, fixture, 32);
    attempt(ALICE, &alice, BASE, UINT64_C(0x100000020), 1, MP_IPC_INVALID);
    attempt(ALICE, &alice, BASE, UINT64_MAX, 1, MP_IPC_INVALID);
    CHECK(mp_ipc_task_exit(&bus, ALICE) == MP_IPC_OK);
    attempt(ALICE, &alice, BASE, 32, 1, MP_IPC_DENIED);
}

int main(void) {
    mp_ipc_init(&bus);
    names_and_grants();
    reject_headers();
    boundaries();
    puts("PASS: one-way inline Mach-shaped sends; task names, grants, 64 sizes, malformed envelopes and atomic refusal");
    return 0;
}
