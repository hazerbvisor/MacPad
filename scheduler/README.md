# Cooperative scheduler

Portable C11 dispatcher for bounded, synthetic MacPad tasks. No host threads,
wall-clock timers or guest OS are involved. Run `sh scheduler/test.sh` from the
repo root; set `CC` or `CFLAGS` to override the local compiler or optimization.

* Initialize one `mp_scheduler` with `mp_sched_init(&s)`, then call
  `mp_sched_add(&s, id)` with a unique nonzero 32-bit ID. At most 32 tasks
  per initialization, including terminal ones. The caller owns per-task state.
* Call `mp_sched_run(&s, tick_budget, step, context)`. Each tick invokes
  `step(context, id)` once. Bound instruction work inside the callback;
  dispatch is cooperative, not preemptive. Ready tasks rotate in insertion
  order across calls, even when the caller budgets only one tick at a time.
* Return `MP_TASK_READY` to yield, `MP_TASK_BLOCKED` to wait for work,
  `MP_TASK_EXITED` to complete, or `MP_TASK_FAULTED` on failure. Unknown
  return values fault only that task. After delivering a message, call
  `mp_sched_wake(&s, receiver_id)` (idempotent for ready tasks). Wakes are
  not buffered: check queued work before blocking. Do not wake terminal tasks.
* The run result contains ticks consumed and total faulted tasks. Status
  `MP_SCHED_BUDGET` means runnable work remains, `MP_SCHED_WAITING` means
  only blocked and possibly terminal tasks remain, and `MP_SCHED_DONE`
  means no live tasks. Check `faults` before treating DONE as success.
  A null scheduler or callback returns INVALID, nested dispatch returns BUSY.
* Use one owner thread. A callback may register a task, wake a peer or
  query state, but must not reset the scheduler or mutate its slots.
