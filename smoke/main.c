#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mp_cpu.h"
#include "mp_fixture.h"
#include "mp_ipc.h"
#include "mp_macho.h"

#define MOVZ_X0(immediate) (0xd2800000u | ((immediate) << 5))
#define MOVK_X0_LSL16(immediate) (0xf2a00000u | ((immediate) << 5))
#define MOVZ_X16(immediate) (0xd2800010u | ((immediate) << 5))
#define SVC 0xd4001001u
#define RET 0xd65f03c0u
#define SEND 1u
#define RECEIVE 2u

typedef struct {
    uint8_t fixture[MP_FIXTURE_CAPACITY];
    const uint8_t *code;
    size_t code_size;
    uint64_t entry;
    mp_cpu cpu;
} task;

static int init_task(task *t, const uint32_t *words, size_t n) {
    const uint8_t seed = 0;
    const size_t length = mp_fixture_build(t->fixture, sizeof t->fixture, words, n, &seed, 1);
    mp_macho_image image;
    if (!length || mp_macho_parse(t->fixture, length, &image) != MP_MACHO_OK)
        return 0;
    for (size_t i = 0; i < image.segment_count; ++i) {
        if (!(image.segments[i].initprot & 4) || image.entry < image.segments[i].vmaddr)
            continue;
        const uint64_t delta = image.entry - image.segments[i].vmaddr;
        const uint64_t f = image.segments[i].fileoff;
        if (f > length || delta > length - f || delta > image.segments[i].filesize ||
            n > (length - f - delta) / 4 || n > (image.segments[i].filesize - delta) / 4)
            continue;
        t->code = t->fixture + f + delta;
        t->code_size = n * 4;
        t->entry = image.entry;
        t->cpu.pc = image.entry;
        return 1;
    }
    return 0;
}

static int svc(task *t, uint64_t cmd) {
    return mp_cpu_run(&t->cpu, t->code, t->code_size, t->entry, 16) == MP_CPU_SVC &&
           t->cpu.x[16] == cmd;
}

static mp_ipc_status_t send_message(mp_ipc_t *bus, const task *t, uint32_t sender, uint32_t port) {
    uint8_t out[4];
    for (unsigned i = 0; i < sizeof out; ++i) out[i] = (uint8_t)(t->cpu.x[0] >> (i * 8));
    return mp_ipc_send(bus, sender, port, out, sizeof out);
}

static int poll_message(mp_ipc_t *bus, task *t, uint32_t receiver, uint32_t port,
                        uint32_t expected_sender, const char *expected) {
    uint8_t out[4];
    size_t size = 0;
    uint32_t sender = 0;
    if (mp_ipc_receive(bus, receiver, port, out, sizeof out, &size, &sender) != MP_IPC_OK ||
        sender != expected_sender || size != sizeof out || memcmp(out, expected, size))
        return 0;
    t->cpu.x[0] = 0;
    for (unsigned i = 0; i < sizeof out; ++i) t->cpu.x[0] |= (uint64_t)out[i] << (i * 8);
    return 1;
}

static int run(void) {
    const uint32_t ping[] = {MOVZ_X0(0x6970u), MOVK_X0_LSL16(0x676eu), MOVZ_X16(SEND), SVC, MOVZ_X16(RECEIVE), SVC, RET};
    const uint32_t pong[] = {MOVZ_X16(RECEIVE), SVC, MOVZ_X0(0x6f70u), MOVK_X0_LSL16(0x676eu), MOVZ_X16(SEND), SVC, RET};
    task a = {0}, b = {0};
    if (!init_task(&a, ping, sizeof ping / sizeof *ping) ||
        !init_task(&b, pong, sizeof pong / sizeof *pong)) return 0;

    mp_ipc_t bus;
    uint32_t inbox_a = 0, inbox_b = 0;
    mp_ipc_init(&bus);
    if (mp_ipc_create(&bus, 1, 1, &inbox_a) != MP_IPC_OK ||
        mp_ipc_create(&bus, 2, 1, &inbox_b) != MP_IPC_OK ||
        mp_ipc_send(&bus, 1, inbox_b, "ping", 4) != MP_IPC_DENIED ||
        mp_ipc_grant_send(&bus, 1, inbox_a, 2) != MP_IPC_OK ||
        mp_ipc_grant_send(&bus, 2, inbox_b, 1) != MP_IPC_OK) return 0;

    return svc(&a, SEND) && send_message(&bus, &a, 1, inbox_b) == MP_IPC_OK &&
           svc(&b, RECEIVE) && poll_message(&bus, &b, 2, inbox_b, 1, "ping") &&
           svc(&b, SEND) && send_message(&bus, &b, 2, inbox_a) == MP_IPC_OK &&
           svc(&a, RECEIVE) && poll_message(&bus, &a, 1, inbox_a, 2, "pong") &&
           mp_cpu_run(&a.cpu, a.code, a.code_size, a.entry, 16) == MP_CPU_EXIT &&
           mp_cpu_run(&b.cpu, b.code, b.code_size, b.entry, 16) == MP_CPU_EXIT;
}

int main(void) {
    if (!run()) {
        fputs("MacPad host smoke test failed\n", stderr);
        return 1;
    }
    puts("PASS: two synthetic Mach-O ARM64 guests exchanged ping/pong and exited");
    return 0;
}
