# Fixed service names: what the host can safely model

A service key is **not** a task-local numeric name, and neither is a send
right. This fixture bridges [service lookup](../services/mp_services.c) to
[inline sends](../darwinmsg/mp_darwinmsg.h) for one serialized, host-owned
session. No host services or clocks are consulted.

1. Reserve a trusted `(task, alias, copied service key)` once. The key
   length is checked now; the directory validates syntax when queried.
   Two tasks may use the same number. In one task, both the number and
   the key are unique, even after a successful poll.
2. Poll with the scheduler-selected caller and a host-selected logical tick.
   Only `MP_NAMES_BOUND` writes the output binding. This calls the existing
   directory, which checks the live client and acquires its grant. The
   designated client may bind to **whoever the trusted host registered**
   for the key at that point. Restrict registration separately.
3. Keep the binding private. Pass it to `mp_darwinmsg_send` for each send.
   The bus checks the current grant and exact port. Repeating a raw
   `mp_services_lookup` here could regrant a revoked right. Polling this
   adapter after success instead returns `MP_NAMES_CONSUMED`. Do not expose
   a second path to raw directory or bus operations to the guest.
4. Keep the directory's existing lifecycle: `mp_services_expire` after
   slices and before mailbox use, plus task cleanup. Never recycle task
   IDs or recreate the bus under live bindings.

A NULL deadline means nonblocking lookup (`ABSENT` when missing).
Otherwise a missing key yields `PENDING` before an **exclusive absolute**
deadline. At or after the deadline, `TIMED_OUT` wins before lookup, without
granting a right. Ticks cannot decrease. Delays are virtual, not Mach timeout
units. No polling loop is hidden here. The host must advance its logical
clock and wake pending tasks, including when everyone is blocked:
`mp_sched_run` alone returns `MP_SCHED_WAITING` with zero additional ticks.

Run `sh guestnames/test.sh`. Exact negative controls:

- `names_are_not_grants`: revoke, poll again, send → consumed then denied.
  Close and re-register the same key → old send sees no port, replacement
  has no grant. The peer's queued message survives both operations.
- `virtual_deadline`: block all, run again (zero ticks), register while
  the client is blocked, wake that client at `UINT64_MAX` → timeout, no
  grant. Wrapping the clock to zero fails.
- `boundaries`: foreign client, malformed key, null/dead name, exhausted
  plan and immediate timeout. Failed polls leave the output unchanged.

This is neither a Mach rights table nor launchd. There are no dynamic
guest registrations, transferable rights, refcounts, service activation,
wall-clock waits, or automatic wakeups. It does not implement send or
receive timeout options.
