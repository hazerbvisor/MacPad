#include "mp_scheduler.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d failed: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static mp_task_state finish(void *context, uint32_t id) {
    (void)context;
    CHECK(id);
    return MP_TASK_EXITED;
}

static void test_limits(void) {
    mp_scheduler s;
    mp_sched_init(&s);
    CHECK(mp_sched_run(NULL, 1, finish, NULL).status == MP_SCHED_INVALID);
    CHECK(mp_sched_run(&s, 1, NULL, NULL).status == MP_SCHED_INVALID);
    CHECK(mp_sched_run(&s, SIZE_MAX, finish, NULL).status == MP_SCHED_DONE);
    CHECK(mp_sched_state(NULL, 1) == MP_TASK_UNKNOWN);
    CHECK(mp_sched_state(&s, 1) == MP_TASK_UNKNOWN);
    CHECK(mp_sched_add(&s, 0) == MP_SCHED_INVALID);
    CHECK(mp_sched_add(NULL, 1) == MP_SCHED_INVALID);
    CHECK(mp_sched_wake(&s, 0) == MP_SCHED_INVALID);
    CHECK(mp_sched_wake(&s, 1) == MP_SCHED_NOT_FOUND);
    CHECK(mp_sched_wake(NULL, 1) == MP_SCHED_INVALID);
    for (size_t i = 0; i < MP_SCHED_CAPACITY; ++i)
        CHECK(mp_sched_add(&s, UINT32_MAX - (uint32_t)i) == MP_SCHED_OK);
    CHECK(mp_sched_add(&s, 1) == MP_SCHED_FULL);
    CHECK(mp_sched_add(&s, UINT32_MAX) == MP_SCHED_DUPLICATE);
    mp_sched_result r = mp_sched_run(&s, 0, finish, NULL);
    CHECK(r.ticks == 0 && r.status == MP_SCHED_BUDGET && r.faults == 0);
    r = mp_sched_run(&s, MP_SCHED_CAPACITY, finish, NULL);
    CHECK(r.status == MP_SCHED_DONE && r.ticks == MP_SCHED_CAPACITY);
    CHECK(mp_sched_wake(&s, UINT32_MAX) == MP_SCHED_TERMINAL);
    CHECK(mp_sched_add(&s, UINT32_MAX) == MP_SCHED_DUPLICATE);
    mp_sched_init(&s);
    CHECK(mp_sched_add(&s, UINT32_MAX) == MP_SCHED_OK);
}

static mp_task_state rotate(void *context, uint32_t id) {
    size_t *n = context;
    CHECK(id == 1 + (*n % MP_SCHED_CAPACITY));
    ++*n;
    return MP_TASK_READY;
}

static void test_fairness(void) {
    mp_scheduler s;
    mp_sched_init(&s);
    for (uint32_t i = 1; i <= MP_SCHED_CAPACITY; ++i)
        CHECK(mp_sched_add(&s, i) == MP_SCHED_OK);
    size_t n = 0;
    for (size_t i = 0; i < 1000; ++i) {
        const size_t budget = i < 500 ? 1 : i % 37;
        const size_t before = n;
        mp_sched_result r = mp_sched_run(&s, budget, rotate, &n);
        CHECK(r.ticks == budget && r.status == MP_SCHED_BUDGET);
        CHECK(n - before == budget && r.faults == 0);
    }
}

typedef struct {
    mp_scheduler *s;
    size_t calls;
} fixture;

static mp_task_state dialogue(void *context, uint32_t id) {
    fixture *f = context;
    CHECK(mp_sched_state(f->s, id) == MP_TASK_READY);
    switch (f->calls++) {
    case 0:
        CHECK(id == 42);
        CHECK(mp_sched_add(f->s, 77) == MP_SCHED_OK);
        CHECK(mp_sched_run(f->s, 1, finish, NULL).status == MP_SCHED_BUSY);
        return MP_TASK_BLOCKED;
    case 1:
        CHECK(id == 77);
        CHECK(mp_sched_state(f->s, 42) == MP_TASK_BLOCKED);
        return MP_TASK_BLOCKED;
    case 2:
        CHECK(id == 77);
        CHECK(mp_sched_wake(f->s, 42) == MP_SCHED_OK);
        return MP_TASK_READY;
    case 3:
        CHECK(id == 42);
        return MP_TASK_EXITED;
    case 4:
        CHECK(id == 77);
        CHECK(mp_sched_wake(f->s, 42) == MP_SCHED_TERMINAL);
        return MP_TASK_EXITED;
    default:
        CHECK(0);
        return MP_TASK_FAULTED;
    }
}

static void test_block_wake(void) {
    mp_scheduler s;
    mp_sched_init(&s);
    fixture f = {&s, 0};
    CHECK(mp_sched_add(&s, 42) == MP_SCHED_OK);
    mp_sched_result r = mp_sched_run(&s, 1, dialogue, &f);
    CHECK(r.status == MP_SCHED_BUDGET && r.ticks == 1);
    r = mp_sched_run(&s, 1, dialogue, &f);
    CHECK(r.status == MP_SCHED_WAITING && r.ticks == 1);
    r = mp_sched_run(&s, SIZE_MAX, dialogue, &f);
    CHECK(r.status == MP_SCHED_WAITING && r.ticks == 0);
    CHECK(mp_sched_wake(&s, 77) == MP_SCHED_OK);
    CHECK(mp_sched_wake(&s, 77) == MP_SCHED_OK);
    r = mp_sched_run(&s, SIZE_MAX, dialogue, &f);
    CHECK(r.status == MP_SCHED_DONE && r.ticks == 3 && r.faults == 0);
    CHECK(f.calls == 5);
    CHECK(mp_sched_state(&s, 77) == MP_TASK_EXITED);
}

static mp_task_state isolate(void *context, uint32_t id) {
    (void)context;
    if (id == 1) return MP_TASK_FAULTED;
    if (id == 2) return MP_TASK_UNKNOWN;
    return MP_TASK_EXITED;
}

static void test_faults(void) {
    mp_scheduler s;
    mp_sched_init(&s);
    for (uint32_t i = 1; i <= 3; ++i) CHECK(mp_sched_add(&s, i) == MP_SCHED_OK);
    mp_sched_result r = mp_sched_run(&s, 2, isolate, NULL);
    CHECK(r.status == MP_SCHED_BUDGET && r.faults == 2);
    CHECK(mp_sched_state(&s, 1) == MP_TASK_FAULTED);
    CHECK(mp_sched_state(&s, 2) == MP_TASK_FAULTED);
    CHECK(mp_sched_wake(&s, 1) == MP_SCHED_TERMINAL);
    r = mp_sched_run(&s, SIZE_MAX, isolate, NULL);
    CHECK(r.status == MP_SCHED_DONE && r.faults == 2 && r.ticks == 1);
    CHECK(mp_sched_state(&s, 3) == MP_TASK_EXITED);
}

int main(void) {
    test_limits();
    test_fairness();
    test_block_wake();
    test_faults();
    puts("scheduler: limits, round robin, blocking/wake and fault isolation passed");
    return EXIT_SUCCESS;
}
