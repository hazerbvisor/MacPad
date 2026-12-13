# Fixture file calls

Run `sh guestcall/test.sh`. This is a register adapter between MacPad's
in-memory fixture files and a task's guest regions. It is not a Darwin
syscall layer and never opens anything on the host.

The scheduler chooses a live task ID, that task's memory, a private operation
and the register array. An example after an authorized configuration trap:

```c
mp_guestcall_status_t status =
    mp_guestcall_dispatch(&fs, &task.mem, id, MP_GUESTCALL_CONFIG, task.cpu.x);
```

See `mp_guestcall.h` for the four operation layouts. Paths are exact byte
spans of up to 255 bytes without a NUL. A nonzero requested read capacity
must fit entirely in one RW region and cannot exceed 4 KiB. PREAD permits a
short read at EOF. CONFIG instead requires the entire nonempty file and
uses a private snapshot of the handle table, so no transient handle escapes.
Only after successful staging is the result copied into the guest in one
write. A failed call changes no guest bytes, registers or live handles.

Call `mp_guestfs_task_exit` when retiring the task. Do not reuse task IDs
within a session or derive the caller's identity from a guest register.
