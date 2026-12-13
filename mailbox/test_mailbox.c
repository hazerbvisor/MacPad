#include "mp_mailbox.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

enum { OWNER = 11, WRITER = 22 };

static void unchanged(mp_ipc_t *bus, uint32_t caller, uint64_t x[31],
                      mp_ipc_status_t expected) {
    uint64_t before[31];
    memcpy(before, x, sizeof before);
    CHECK(mp_mailbox_dispatch(bus, caller, x) == expected);
    CHECK(memcmp(before, x, sizeof before) == 0);
}

static void retry_and_fifo(void) {
    mp_ipc_t bus;
    mp_ipc_init(&bus);
    uint32_t port;
    CHECK(mp_ipc_create(&bus, OWNER, 2, &port) == MP_IPC_OK);
    uint64_t rx[31] = {UINT64_MAX, port, 8, UINT64_MAX, [16] = MP_MAILBOX_RECEIVE};
    uint64_t tx[31] = {UINT64_MAX, port, 0, OWNER, [16] = MP_MAILBOX_SEND};
    unchanged(&bus, OWNER, rx, MP_IPC_EMPTY);
    unchanged(&bus, WRITER, tx, MP_IPC_DENIED);
    unchanged(&bus, OWNER, tx, MP_IPC_DENIED);
    CHECK(mp_ipc_grant_send(&bus, OWNER, port, WRITER) == MP_IPC_OK);
    unchanged(&bus, WRITER, tx, MP_IPC_OK);
    tx[0] = UINT64_C(0xff01020304050680);
    tx[2] = 8;
    unchanged(&bus, WRITER, tx, MP_IPC_OK);
    tx[0] = 1;
    unchanged(&bus, WRITER, tx, MP_IPC_FULL);
    unchanged(&bus, WRITER, rx, MP_IPC_DENIED);

    /* Replay the initial empty receive with no changes to the input words. */
    CHECK(mp_mailbox_dispatch(&bus, OWNER, rx) == MP_IPC_OK);
    CHECK(rx[0] == 0 && rx[2] == 0 && rx[3] == WRITER);
    rx[2] = 7;
    unchanged(&bus, OWNER, rx, MP_IPC_TOO_SMALL);
    rx[2] = 8;
    CHECK(mp_mailbox_dispatch(&bus, OWNER, rx) == MP_IPC_OK);
    CHECK(rx[0] == UINT64_C(0xff01020304050680) && rx[2] == 8 && rx[3] == WRITER);
    unchanged(&bus, OWNER, rx, MP_IPC_EMPTY);

    CHECK(mp_ipc_task_exit(&bus, WRITER) == MP_IPC_OK);
    unchanged(&bus, WRITER, tx, MP_IPC_DENIED);
    CHECK(mp_ipc_task_exit(&bus, OWNER) == MP_IPC_OK);
    unchanged(&bus, OWNER, rx, MP_IPC_NO_PORT);
}

static void byte_order_and_bounds(void) {
    mp_ipc_t bus;
    mp_ipc_init(&bus);
    uint32_t port;
    CHECK(mp_ipc_create(&bus, OWNER, 1, &port) == MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&bus, OWNER, port, WRITER) == MP_IPC_OK);
    const unsigned char bytes[] = {0x88, 0, 0x66, 0x55, 0x44, 0x33, 0x22, 0xf1, 0xaa};
    const uint64_t word = UINT64_C(0xf122334455660088);
    for (size_t n = 0; n <= MP_MAILBOX_MAX_BYTES; ++n) {
        uint64_t tx[31] = {word, port, n, [16] = MP_MAILBOX_SEND};
        unsigned char actual[8];
        size_t count;
        uint32_t sender;
        unchanged(&bus, WRITER, tx, MP_IPC_OK);
        CHECK(mp_ipc_receive(&bus, OWNER, port, actual, sizeof actual, &count,
                             &sender) == MP_IPC_OK);
        CHECK(count == n && sender == WRITER && !memcmp(actual, bytes, n));

        CHECK(mp_ipc_send(&bus, WRITER, port, bytes, n) == MP_IPC_OK);
        uint64_t rx[31], expected[31];
        for (size_t i = 0; i < 31; ++i) rx[i] = UINT64_MAX - i;
        rx[1] = port;
        rx[2] = n ? 8 : 0;
        rx[16] = MP_MAILBOX_RECEIVE;
        memcpy(expected, rx, sizeof rx);
        expected[0] = n == 8 ? word : word & ((UINT64_C(1) << (8 * n)) - 1);
        expected[2] = n;
        expected[3] = WRITER;
        CHECK(mp_mailbox_dispatch(&bus, OWNER, rx) == MP_IPC_OK);
        CHECK(!memcmp(expected, rx, sizeof rx));
    }

    /* A host-side oversized message cannot be silently truncated or popped. */
    CHECK(mp_ipc_send(&bus, WRITER, port, bytes, sizeof bytes) == MP_IPC_OK);
    uint64_t rx[31] = {0, port, 8, [16] = MP_MAILBOX_RECEIVE};
    unchanged(&bus, OWNER, rx, MP_IPC_TOO_SMALL);
    unsigned char actual[sizeof bytes];
    size_t count;
    CHECK(mp_ipc_receive(&bus, OWNER, port, actual, sizeof actual, &count,
                         NULL) == MP_IPC_OK);
    CHECK(count == sizeof bytes && !memcmp(actual, bytes, count));
}

static void invalid_words(void) {
    mp_ipc_t bus;
    mp_ipc_init(&bus);
    uint32_t port;
    CHECK(mp_ipc_create(&bus, OWNER, 1, &port) == MP_IPC_OK);
    CHECK(mp_ipc_grant_send(&bus, OWNER, port, WRITER) == MP_IPC_OK);
    uint64_t x[31] = {1, port, 1, [16] = MP_MAILBOX_SEND};
    CHECK(mp_mailbox_dispatch(&bus, WRITER, NULL) == MP_IPC_INVALID);
    unchanged(NULL, WRITER, x, MP_IPC_INVALID);
    unchanged(&bus, 0, x, MP_IPC_INVALID);
    x[16] = (UINT64_C(1) << 32) | MP_MAILBOX_SEND;
    unchanged(&bus, WRITER, x, MP_IPC_INVALID);
    x[16] = 0;
    unchanged(&bus, WRITER, x, MP_IPC_INVALID);
    for (unsigned op = MP_MAILBOX_SEND; op <= MP_MAILBOX_RECEIVE; ++op) {
        uint32_t task = op == MP_MAILBOX_SEND ? WRITER : OWNER;
        x[16] = op;
        x[2] = 1;
        x[1] = 0;
        unchanged(&bus, task, x, MP_IPC_INVALID);
        x[1] = (UINT64_C(1) << 32) | port;
        unchanged(&bus, task, x, MP_IPC_INVALID);
        x[1] = port;
        x[2] = 9;
        unchanged(&bus, task, x, MP_IPC_INVALID);
        x[2] = UINT64_MAX;
        unchanged(&bus, task, x, MP_IPC_INVALID);
    }
    x[2] = 8;
    unchanged(&bus, OWNER, x, MP_IPC_EMPTY);
}

typedef struct {
    unsigned calls;
    int result;
} source;

static int fixture_read(void *ctx, uint64_t address, uint8_t *out, size_t length) {
    source *src = ctx;
    const uint8_t bytes[] = {0x80, 0x00, 0x42, 0x7f, 0xab, 0xcd, 0xef, 0xf1};
    ++src->calls;
    CHECK(address == UINT64_MAX - (length - 1));
    CHECK(length > 0 && length <= sizeof bytes);
    /* Even a failed callback may have modified the scratch buffer. */
    memcpy(out, bytes, length);
    return src->result;
}

static void guest_service_read(void) {
    source src = {0, 1};
    uint64_t out = UINT64_MAX;
    CHECK(!mp_mailbox_read_guest_u64(NULL, &src, 0, 1, &out));
    CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, 0, 1, NULL));
    CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, 0, 0, &out));
    CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, 0, 9, &out));
    CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, 0, SIZE_MAX, &out));
    CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, UINT64_MAX, 2, &out));
    CHECK(src.calls == 0 && out == UINT64_MAX);
    for (int result = -1; result <= 2; ++result) {
        if (result == 1) continue;
        src.result = result;
        CHECK(!mp_mailbox_read_guest_u64(fixture_read, &src, UINT64_MAX - 7, 8, &out));
        CHECK(out == UINT64_MAX);
    }
    CHECK(src.calls == 3);
    src.result = 1;
    const uint64_t expected = UINT64_C(0xf1efcdab7f420080);
    for (size_t n = 1; n <= 8; ++n) {
        CHECK(mp_mailbox_read_guest_u64(fixture_read, &src, UINT64_MAX - (n - 1), n, &out) == 1);
        CHECK(out == (expected & (UINT64_MAX >> (8 * (8 - n)))));
    }
    CHECK(src.calls == 11);
}

int main(void) {
    retry_and_fifo();
    byte_order_and_bounds();
    invalid_words();
    guest_service_read();
    puts("mailbox: retry, FIFO, permissions, register ABI, bounds and guest reads passed");
    return EXIT_SUCCESS;
}
