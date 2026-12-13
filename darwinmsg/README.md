# One-way guest message adapter

`mp_darwinmsg_send` copies a **single original guest fixture** from a private
[guest memory region](../guestdata/mp_guestdata.h) into a MacPad
[local queue](../ipc/README.md). It never sends to a host Mach port. It is
not a guest trap implementation or a general-purpose Mach IPC bridge.

The host serializes calls, selects the active task and supplies that task's
memory and one binding from the same session. For example, after the owner
grants the caller a send right to a local bus port:

```c
mp_darwinmsg_name_t binding = {caller, 0x73ab, port};
mp_ipc_status_t rc = mp_darwinmsg_send(&bus, &memory, caller, &binding,
                                       guest_address, 32, MP_DARWINMSG_SEND);
```

The [example](test_darwinmsg.c) is an original little-endian byte sequence.
The first six 32-bit words are a user-space header:

| Offset | Meaning | Required value |
| ---: | --- | --- |
| 0 | Dispositions and flags | remote COPY_SEND (19) only |
| 4 | Total bytes | same as caller's send size |
| 8 | Destination | caller's bound name, neither null nor dead |
| 12 | Reply name | 0 |
| 16 | Voucher name | 0 |
| 20 | Message ID | any 32-bit pattern, preserved without conversion |

A guest name is not an internal port ID. Two senders can use the same name
for different destinations. The bus still checks the current send grant
and queue capacity. The internal payload consists of the four ID bytes
followed by 0–252 opaque inline bytes. No bytes convey rights. The queue
records the actual sender independently. A failed send neither consumes
a grant nor changes a queue or guest memory.

## Scope

The fields follow Apple's XNU [user header][header], [disposition masks][bits],
[COPY_SEND][copy], [send option][option] and [port names][names]. MacPad
requires options exactly 1, a nonzero four-byte-aligned address, and a
four-byte-multiple size of 24–276 entirely inside one region. These limits
and the exact size equality are **fixture policy**, not claims about all
Darwin calls. In particular, XNU takes [separate trap arguments][trap].
MacPad returns local IPC statuses, not Darwin return codes.

There is no `mach_msg2` argument packing, receive-side header conversion,
reply right, trailer, transferred right, descriptor, out-of-line memory,
voucher, timer, blocking wait, MIG server, bootstrap service or XNU name
allocation. Unsupported header bits and option combinations are rejected,
not masked. Keep this adapter's queues separate from unrelated protocols.

Run `sh darwinmsg/test.sh`. The test uses a host-created byte array, not
any Apple image. It attempts every total size from 0 to 280, all 31 other
remote dispositions, each other header or option bit, and every split and
truncation of a 32-byte message. It also tests revoked, reused and
sender-scoped names, deep copying and failure atomicity.

[header]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L548-L598
[bits]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L104-L165
[copy]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L301-L320
[option]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L920-L930
[names]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/port.h#L195-L210
[trap]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/mach_msg.c#L773-L799
