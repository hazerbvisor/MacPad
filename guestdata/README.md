# Guest data buffers

Give each synthetic task one initialized `mp_guestdata_t`. Each has independent
storage for up to 8 non-overlapping regions totalling 4 KiB. Region bases are
64-bit guest byte offsets, unrelated to host addresses. The optional initial
bytes are copied, not borrowed. A null initializer requests zero fill.

```c
mp_guestdata_t data;
mp_guestdata_init(&data);
if (mp_guestdata_add(&data, 100, 4, MP_GUESTDATA_RO, "ping") != MP_GUESTDATA_OK)
    return 1;
char message[4];
if (mp_guestdata_read(&data, 100, message, sizeof message) != MP_GUESTDATA_OK)
    return 1;
```

| Guest region | Read | Write | Fetch instruction bytes |
| --- | --- | --- | --- |
| `MP_GUESTDATA_RO` | Yes | No | No |
| `MP_GUESTDATA_RW` | Yes | Yes | No |
| `MP_GUESTDATA_RX` | Yes | No | Yes |

`mp_guestdata_fetch` copies bytes from one RX region for interpretation only.
It cannot execute them or change host permissions. The guest CPU handles
instruction alignment and byte order. The modes are not combinable.

Nonempty transfers must fit within one region, even if adjacent regions have
identical permissions. Unmapped or crossing transfers return `MP_GUESTDATA_RANGE`
before checking permissions. A rejected transfer leaves the destination unchanged.

Use `mp_guestdata_check_write` to check the destination before consuming a
message. It does not reserve a region. Keep the task's mapping stable while
checking and writing; `mp_guestdata_write` rechecks the destination.

Reset with `mp_guestdata_init`; no heap allocation or external platform API is used.
All host buffers must be valid and distinct from the state. Serialize access
per task. This helper is not a VM, host security boundary, or executable store.

Run `sh guestdata/test.sh` from the repository root.
