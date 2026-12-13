# Local guest ports

This is **not the Mach ABI**. These are session-local, nonblocking FIFO mailboxes
with a single receive owner and explicitly granted send rights. There is no
connection to host ports, sockets, or services. Port IDs are visible names,
not credentials: only the scheduler chooses the caller's ID.

```c
#include "mp_ipc.h"

mp_ipc_status_t open_channel(mp_ipc_t *bus, uint32_t *port) {
    mp_ipc_status_t rc = mp_ipc_create(bus, 2, 4, port);
    if (rc != MP_IPC_OK) return rc;
    return mp_ipc_grant_send(bus, 2, *port, 1);
}
```

After `mp_ipc_init(&bus)`, call `open_channel(&bus, &port)` to let task 1
send to task 2. See `tests/test_ipc.c` for both sides of a round trip. The scheduler must:

- Initialize one bus per session, serialize access, and never reuse task IDs.
- Validate and copy guest buffers into host-owned scratch storage before calling;
  never supply guest addresses directly. Check destination access before dequeue.
- Retry on `MP_IPC_EMPTY` or `MP_IPC_FULL` after scheduling a peer. A short
  buffer gets `MP_IPC_TOO_SMALL` plus the required size without consuming data.
- Call `mp_ipc_task_exit` to close an exiting task's ports and revoke its
  grants. Previously sent messages survive if their destination survives.

Each bus holds eight ports, each with up to eight senders, eight slots, and
256 bytes per message. Port names increase monotonically, starting at 1.
Reinitialization invalidates the whole session. No allocation or threading
library is required.

Run `sh ipc/test.sh` from the repo root. With a compatible compiler,
`CC=clang sh ipc/test.sh -fsanitize=address,undefined` enables sanitizers.
