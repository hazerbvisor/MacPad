#ifndef MACPAD_MP_SCHEDULER_H
#define MACPAD_MP_SCHEDULER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Small, single-owner scheduler. Initialize once, before any other operation.
 * Storage is public for stack allocation; do not edit its fields directly. */
enum { MP_SCHED_CAPACITY = 32 };

typedef enum {
    MP_TASK_UNKNOWN = 0, MP_TASK_READY, MP_TASK_BLOCKED,
    MP_TASK_EXITED, MP_TASK_FAULTED
} mp_task_state;

typedef enum {
    MP_SCHED_OK = 0, MP_SCHED_INVALID, MP_SCHED_BUSY, MP_SCHED_DUPLICATE,
    MP_SCHED_FULL, MP_SCHED_NOT_FOUND, MP_SCHED_TERMINAL,
    MP_SCHED_DONE, MP_SCHED_WAITING, MP_SCHED_BUDGET
} mp_sched_status;

typedef struct {
    struct {
        uint32_t id;
        mp_task_state state;
    } slots[MP_SCHED_CAPACITY];
    size_t count;
    size_t next;
    bool running;
} mp_scheduler;

typedef struct {
    mp_sched_status status;
    size_t ticks;  /* Number of callbacks in this invocation. */
    size_t faults; /* Total number of faulted tasks in this scheduler. */
} mp_sched_result;

typedef mp_task_state (*mp_sched_step)(void *context, uint32_t id);

void mp_sched_init(mp_scheduler *s);
mp_sched_status mp_sched_add(mp_scheduler *s, uint32_t id);
mp_task_state mp_sched_state(const mp_scheduler *s, uint32_t id);
mp_sched_status mp_sched_wake(mp_scheduler *s, uint32_t id);

/* Callbacks run synchronously. Each must return after a bounded amount of work.
 * A callback may query state, add another task, or wake a blocked peer.
 * It may not reset the scheduler. Recursive dispatch returns MP_SCHED_BUSY. */
mp_sched_result mp_sched_run(mp_scheduler *s, size_t budget, mp_sched_step step,
                             void *context);

#endif
