# Inline guest message adapter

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

## Receiver export

`mp_darwinmsg_receive` accepts the **receiver**'s task-local name and exact
receive option 2. The destination is one writable, four-byte-aligned guest
region. The entire advertised capacity must be writable, nonzero and a
multiple of four, up to the guest-data limit. Only the actual output bytes
are changed. The message requires 32–284 bytes including its trailer.

For this restricted no-reply case, [copy-in][normal] normalizes COPY_SEND
to [PORT_SEND][port-send] (17), and [copy-out][reverse] moves the
destination to the local field. The returned header is six LE32 words:
`0x1100, msgh_size, 0, receiver_name, 0, original_id`. The inline data is
unchanged. An eight-byte [format-0 trailer][trailer] (LE32 words 0, 8)
follows the message but is not counted in `msgh_size`. No host sender,
task ID, bus ID or original sender-local name is exported.

The host must serialize the entire operation, including all guest memory
accesses. The [bus](../ipc/mp_ipc.h) stores every queue inline, so a value
copy is independent. The adapter dequeues only on that copy, validates
the packet, publishes a single checked write and then commits the staged
bus by value. This preserves even a malformed empty packet; zero-capacity
receive on the live bus would consume it. A rejected packet remains queued,
so do not mix other protocols into this queue. This is a fixture tradeoff:
each receive stages one whole bus (17,928 bytes on the Linux test host).
If the bus ever owns pointers or permits concurrent changes, replace the
snapshot with a queue-owned peek and conditional commit first.

The [receive tests](test_receive.c) compare both live objects byte for byte
on failure. They cover short and split destinations, unsupported options,
wrong names, denied receive rights, stale ports, malformed payloads and
successful retries with exact header, trailer, padding and FIFO checks.

## Scope

The fields follow Apple's XNU [user header][header], [disposition masks][bits],
[COPY_SEND][copy], [send option][option] and [port names][names]. The send adapter
requires options exactly 1, a nonzero four-byte-aligned address, and a
four-byte-multiple size of 24–276 entirely inside one region. These limits
and the exact size equality are **fixture policy**, not claims about all
Darwin calls. In particular, XNU takes [separate trap arguments][trap].
MacPad returns local IPC statuses, not Darwin return codes.

The separate [guest endpoint layer](../guestports/) unpacks a limited
nonblocking `mach_msg2` profile for this adapter. The adapter itself
does not implement trap packing, combined send/receive, reply
right, extended trailer, transferred right, descriptor, out-of-line memory,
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

[normal]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_object.c#L458-L477
[port-send]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L887-L892
[reverse]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_kmsg.c#L3404-L3407
[trailer]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L637-L645
