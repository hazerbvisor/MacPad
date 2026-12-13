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

Nonempty transfers must fit within one region, even if adjacent regions have
identical permissions. A rejected transfer never partially writes. Reset with
`mp_guestdata_init`; no heap allocation or external platform API is used.
All host buffers must be valid and distinct from the state. Serialize access
per task. This helper is not a VM, host security boundary, or executable store.

Run `sh guestdata/test.sh` from the repository root.
