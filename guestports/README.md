# Guest-owned service endpoints

The historical public launchd [service constructor][service] obtains a receive
right, then makes a send right under the same name. Its [wrappers][runtime]
target the current task. MacPad's loader already creates private task and
reply names, but those alone cannot create a service mailbox. This optional
adapter lets a **guest app** request its own mailbox and exercise both
directions under the serialized [loader-to-app route](../bootroute/).

## Contract

After opening the route and before running it, call
`mp_guestports_open(&route.endpoints, &route.ports, first_name)` once and
check its return value. Reserve the names `first_name + 0x100*i` for this
task, for `0 <= i < MP_IPC_MAX_PORTS`. Zero, dead names, wrap and collisions
with the task or reply name are rejected. Keep the route and its borrowed
objects at stable addresses until `mp_bootroute_close`, which destroys
these queues before releasing the startup rights. The table is disabled
by default. All names and rights are local to the virtual task and bus.
No host Mach service, host pointer, path or symbol is exposed.

The app issues [SVC #0x80][arm] with a full-width sign-extended X16
[selector][numbers]. The caller identity comes from the active process.
The supported subset is intentionally narrow:

- **-28**: return the live, cached task name. This does not count extra
  references or restore revoked grants.
- **-16**: [allocate][allocate] a [receive right][right] for the current
  task. Validate a whole aligned four-byte guest stack span before creating
  the local [depth-five][depth] queue and storing the name there as LE32.
- **-21**: [insert][insert] exactly one [MAKE_SEND][make] for the same
  name. A receive right alone does not let the owner send.
- **-47**: unpack [mach_msg2][packing] X0–X7 for one immediate inline send
  (`0x400000011`: [MQ_CALL][mq], SEND_MSG, SEND_TIMEOUT) or receive
  (`0x102`: RCV_MSG, RCV_TIMEOUT). [Timeout][options] and unused fields
  must be zero. The header must exactly match the packed send arguments.
  The whole buffer must fit a single guest stack span. The [wire adapter][wire]
  checks the queue and exports a minimal trailer. Live right loss and full
  or empty queues return guest [message errors][errors]; unsupported shapes
  stop without committing a queued message or a partial copyout.

## Evidence and limits

Run `sh tests/bootcombined/test.sh` with Clang, Mach-O LLD and Python 3.
Our [linked ARM64 app](probe.s) enters through each original bootstrap layout,
checks that the port cannot send before MAKE_SEND, then sends five changing
payloads derived from argv and the assigned name. It receives them FIFO,
checks the reversed header, trailer and guard bytes, writes the final
received byte to virtual stdout and exits 42. Both single-instruction and
larger slices are checked. [Controls](../tests/bootcombined/ports.c) include
revocation, retirement, bad selectors, bad copyout, mismatched headers,
queue exhaustion and preserving the first queued payload on a short buffer.

This is one self-addressed guest queue profile, not Apple's launchd, dyld,
XNU or a boot test. It does not model port sets (also [used by launchd][sets]),
right transfer, registration or lookup, cross-task bindings, complex
messages, blocking waits, MIG, or an event loop. The source links describe
the public design and ABI; the profile restrictions are MacPad's own.

[service]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/core.c#L6338-L6348
[runtime]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L723-L754
[sets]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L188-L191
[arm]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/arm/syscall_sw.h#L106-L117
[numbers]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/syscall_sw.h#L92-L128
[allocate]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/mach_kernelrpc.c#L168-L180
[insert]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/mach_kernelrpc.c#L227-L246
[right]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/port.h#L253-L270
[depth]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/port.h#L360-L368
[make]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L334-L344
[packing]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L1477-L1510
[mq]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L1083-L1090
[options]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L1007-L1029
[errors]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L1330-L1377
[wire]: ../darwinmsg/
