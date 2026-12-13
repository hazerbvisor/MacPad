# Read-only fixture files

Run `sh guestfs/test.sh`. This is an in-memory namespace for original test
data, not Darwin syscalls, a loader, or an interface to the host filesystem.
The module never follows a path outside the registered table.

The host initializes one table per session and serializes operations. File
descriptors are copied; their immutable byte arrays and path strings remain
borrowed from the host. The scheduler supplies nonzero task IDs. Names are
case-sensitive absolute ASCII paths with letters, digits, dots, hyphens and
underscores in each component. Empty, dot and dot-dot components are rejected.
Pass the exact byte length to open, without a NUL. Identical names under
different owners are independent.

The table accepts 16 files up to 4 MiB each, 255-byte names, 16 live handles
and 4 KiB reads. Reads are position-independent. They can stop at EOF but fail
past EOF; an error changes neither the destination nor the byte count. Closed
handles never repeat within a session. Task exit removes that task's files
and handles. Do not carry handles or task IDs across sessions.

For a guest read, copy the name from guest memory to bounded host scratch.
Validate register widths before narrowing, and use only the scheduler's task
ID. Stage the result of `mp_guestfs_pread` in a separate host buffer. For an
exact-length request, check the returned length before committing. Copy a
nonempty result in **one** `mp_guestdata_write` into a single RW region and
publish the count only on success. A zero-length result needs no write.
Never send table structs, host paths or host pointers to the guest.
