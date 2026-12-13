#include "mp_scheduler.h"

void mp_sched_init(mp_scheduler *s) {
    if (s) *s = (mp_scheduler){0};
}

static size_t slot_for(const mp_scheduler *s, uint32_t id) {
    for (size_t i = 0; i < s->count; ++i) {
        if (s->slots[i].id == id) return i;
    }
    return s->count;
}

mp_sched_status mp_sched_add(mp_scheduler *s, uint32_t id) {
    if (!s || !id) return MP_SCHED_INVALID;
    if (slot_for(s, id) != s->count) return MP_SCHED_DUPLICATE;
    if (s->count == MP_SCHED_CAPACITY) return MP_SCHED_FULL;
    s->slots[s->count].id = id;
    s->slots[s->count].state = MP_TASK_READY;
    ++s->count;
    return MP_SCHED_OK;
}

mp_task_state mp_sched_state(const mp_scheduler *s, uint32_t id) {
    if (!s || !id) return MP_TASK_UNKNOWN;
    const size_t i = slot_for(s, id);
    return i == s->count ? MP_TASK_UNKNOWN : s->slots[i].state;
}

mp_sched_status mp_sched_wake(mp_scheduler *s, uint32_t id) {
    if (!s || !id) return MP_SCHED_INVALID;
    const size_t i = slot_for(s, id);
    if (i == s->count) return MP_SCHED_NOT_FOUND;
    const mp_task_state state = s->slots[i].state;
    if (state != MP_TASK_BLOCKED && state != MP_TASK_READY)
        return MP_SCHED_TERMINAL;
    s->slots[i].state = MP_TASK_READY;
    return MP_SCHED_OK;
}

/* Return either the next ready index or count. A full scan is bounded, even
 * when every receiver is waiting. The round-robin cursor lives across calls. */
static size_t next_ready(const mp_scheduler *s) {
    size_t i = s->next;
    for (size_t n = 0; n < s->count; ++n) {
        if (s->slots[i].state == MP_TASK_READY) return i;
        if (++i == s->count) i = 0;
    }
    return s->count;
}

mp_sched_result mp_sched_run(mp_scheduler *s, size_t budget,
                             mp_sched_step step, void *context) {
    mp_sched_result r = {MP_SCHED_INVALID, 0, 0};
    if (!s || !step) return r;
    if (s->running) {
        r.status = MP_SCHED_BUSY;
        return r;
    }

    s->running = true;
    while (r.ticks < budget) {
        const size_t i = next_ready(s);
        if (i == s->count) break;

        const mp_task_state state = step(context, s->slots[i].id);
        ++r.ticks;
        /* count may have increased if the callback registered a new task. */
        s->next = (i + 1 == s->count) ? 0 : i + 1;
        switch (state) {
        case MP_TASK_READY:
        case MP_TASK_BLOCKED:
        case MP_TASK_EXITED:
        case MP_TASK_FAULTED:
            s->slots[i].state = state;
            break;
        default:
            s->slots[i].state = MP_TASK_FAULTED;
            break;
        }
    }
    s->running = false;

    /* The last tick can complete the workload or block the final task.
     * Neither case should be reported as budget exhaustion. */
    r.status = MP_SCHED_DONE;
    for (size_t i = 0; i < s->count; ++i) {
        const mp_task_state state = s->slots[i].state;
        if (state == MP_TASK_READY) r.status = MP_SCHED_BUDGET;
        if (state == MP_TASK_BLOCKED && r.status == MP_SCHED_DONE)
            r.status = MP_SCHED_WAITING;
        if (state == MP_TASK_FAULTED) ++r.faults;
    }
    return r;
}
