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

For repeated [service resets][reset], use
`mp_guestports_open_range(&route.endpoints, &route.ports, first_name, limit)`
**instead** and reserve the whole range up front. This allows `limit`
allocations over the session but still only `MP_IPC_MAX_PORTS` simultaneous
entries, including sets and retained dead names. Internal slots can be
reused; the new service always has a fresh name and an empty queue.
Exhausting either bound returns KERN_NO_SPACE without writing the output.

The app issues [SVC #0x80][arm] with a full-width sign-extended X16
[selector][numbers]. The caller identity comes from the active process.
The supported subset is intentionally narrow:

- **-28**: return the live, cached task name. This does not count extra
  references or restore revoked grants.
- **-16**: [allocate][allocate] a [receive right or port set][right] for
  the current task and store the name as LE32 after validating a whole
  aligned four-byte stack span. A receive right owns a [depth-five][depth]
  queue. A set consumes a name but not a queue.
- **-18**: [deallocate][release] one local send or dead-name reference.
  Releasing the [last send][last] revokes that grant, not the receiver.
- **-19**: [modify refs][release] only to [close a receive right][closeport]
  (RIGHT_RECEIVE, delta -1). Discard membership and queued messages.
  Any remaining sends now refer to a [dead name][dead]; the last -18
  retires it. No set destruction, notifications or transfer of rights.
- **-20**: [move a member][move] to one set or remove it with a null
  destination. A move never grants send access or copies packets. A
  failed move leaves the previous membership unchanged.
- **-21**: [insert][insert] a [MAKE_SEND][make] or [COPY_SEND][same]
  for the same name. A receiver alone cannot send. Copies require a live
  send right. More than 255 local references or attempts to renew a
  revoked grant stop as unsupported rather than wrapping or regranting.
- **-47**: unpack [mach_msg2][packing] X0–X7 for one immediate inline send
  (`0x400000011`: [MQ_CALL][mq], SEND_MSG, SEND_TIMEOUT) or receive
  (`0x102`: RCV_MSG, RCV_TIMEOUT). [Timeout][options] and unused fields
  must be zero. The header must exactly match the packed send arguments.
  The whole buffer must fit a single guest stack span. The [wire adapter][wire]
  checks the queue and exports a minimal trailer. Live right loss and full
  or empty queues return guest [message errors][errors]; unsupported shapes
  stop without committing a queued message or a partial copyout.

The two [runtime sets][sets] and [member moves][register] used by historic
launchd motivate this subset. On [receive from a set][receive], the exported
header identifies the **member**. The scheduler is serialized; instead of
XNU wait queues, MacPad polls readiness starting at a per-set cursor.
It rotates only after successful delivery. Each member remains FIFO;
cross-member arrival order is not promised. Direct receive by a member
name also works. Names are never rebound after port destruction.

## Guest-to-guest service requests

A service queue must accept requests from **another task**, not just
itself. The [launchd guide][ondemand] describes the purpose of these
ports. MacPad now models delivery after a trusted binding decision. It
does not decide what jobs to start or expose any real system ports.

After both guests have acquired their task and reply rights and the
service has allocated a receive right and made a send right, the
serialized scheduler may call
`mp_guestports_bind_send(client, alias, service, receive_name)`. The two
tables must be live at stable addresses on the **same private bus** with
the same virtual kernel and distinct task IDs. The host supplies the
binding, not guest registers. The caller reserves the client's alias
outside its entire allocation range, task and reply names. It must not
adopt an existing bus grant. A failure does not install a partial right.

- One send-only alias per client lifetime and one inbound link per
  receiving table at a time. Only COPY_SEND can duplicate this reference.
  The client cannot receive from or destroy the service's mailbox.
- Each send checks the original private grant and exact port ID through
  the [wire adapter][wire]. A successful delivery rearms the **receiver's**
  watched set. Its receipt carries its own local member name, not the
  client's alias. Releasing the final send reference does not erase
  already delivered packets.
- Replacing the receiver retires the old link. An alias can never bind
  to the replacement. Close each table at task termination, before
  freeing its storage or task; either close order detaches the backlinks.
  Keep task IDs unique throughout the session.
- A response requires a second, separately authorized one-way link.
  This is not a transferred reply right, guest bootstrap lookup or MIG.

## Optional immediate readiness

The historical launchd [registration helper][change] requests an in-place
receipt with EV_CLEAR. Its [poll loop][poll] provides an explicit zero
timeout and space for 100 events. To enable this separate, narrow path
after opening the endpoint table, call
`mp_guestports_enable_events(&route.endpoints, reserved_fd)` once. The
caller reserves a private app-only number in 3…INT32_MAX. No host file
descriptor, timer, syscall, callback or port is involved.

- [kqueue (362) and kevent (363)][syscalls] are BSD calls. The guest opens
  one queue; a second simultaneous open returns EMFILE. [close (6)][close]
  discards the watch, and closing an inactive descriptor returns EBADF.
- One [legacy LP64 event][event] per change, with a known local set name,
  EVFILT_MACHPORT, EV_ADD or EV_DELETE, EV_CLEAR and EV_RECEIPT, zero
  filter flags and data. Read the entire 32-byte record before overwriting
  the output; [EV_ERROR on a receipt][receipt] carries zero on success or
  ENOENT on repeated delete. Treat the 64-bit udata as an opaque cookie.
- No changes and a [zero timespec][timeout] request an immediate poll.
  Verify the whole advertised buffer of 1–100 records. At most one set
  can be watched, so return zero or one record. Its identifier is the
  set, and [data names the ready member][note]. A poll does not consume a
  message, rotate the FIFO cursor or execute the cookie. After delivery a
  successful guest send to the watched set, a ready member moving in or
  explicit re-registration rearms this fixture's EV_CLEAR notification.
  The host must not inject raw bus packets into these guest-only queues.

## Evidence and limits

Run `sh tests/bootcombined/test.sh` with Clang, Mach-O LLD and Python 3.
Our [linked ARM64 app](probe.s) enters through each original bootstrap layout,
checks that the port cannot send before MAKE_SEND, then sends five changing
payloads derived from argv and the assigned name. It receives them FIFO,
checks the reversed header, trailer and guard bytes, writes the final
received byte to virtual stdout and exits 42. Before writing it exercises two
sets, two members, delivery rotation, moving with a queued message, invalid
moves, detachment and direct receipt. Both single-instruction and
larger slices are checked. [Controls](../tests/bootcombined/ports.c) include
revocation, retirement, bad selectors, bad copyout, mismatched headers,
queue exhaustion and preserving the first queued payload on a short buffer.

An [event-enabled variant](events.inc) of the same linked app verifies
descriptor exhaustion, in-place receipts, non-consuming readiness, clear,
rearming on a member move, delete and stale-close behavior. Six controls
per layout reject missing opt-in, unsupported filters, bad receipt and poll
spans, blocking waits and nonzero deadlines. None consume pending messages.

The [reset variant](reset.inc) follows the historical launchd
[close/deallocate/allocate/make-send sequence][reset] 16 times per run, in
two layouts with two slice sizes. It leaves a packet pending before each
close, rejects stale sends and receives, then delivers only the replacement
member's packet. [Direct tests](../tests/bootcombined/lifecycle.c) also cover
reference exhaustion, revoked grants, malformed selectors and arguments,
dead names used as sets, name range limits and collisions.

The [two-guest test](../tests/bootcombined/peers.c) starts two copies of
the same [original app](peers.s) through separate fixture loaders and
private stacks. The host schedules and grants, but never writes packets or
results. The client sends two different challenges; the service observes
each via EV_CLEAR, receives through its set and sends a computed response.
The client checks both responses, then checks a stale send after service
replacement. Controls include wrong alias, revocation before copy and
before send, and freeing either peer mid-exchange. Cross-bus grants,
collisions and importing another caller's grant are also rejected.

With a static ARM64 compiler and QEMU, `sh tests/bootcombined/test.sh --qemu`
checks each translated arithmetic block on the longer two-guest slices
against the interpreter. The short slices still use the interpreter.
This is an offline comparison, not live JIT or an iPad measurement.

## Inherited task bootstrap port

Apple's published launchd [bootstrap initialization][bootstrapinit] reads the
task's bootstrap port before querying its own service namespace. That is
distinct from a service-name lookup. The opted-in post-handoff path supports
the self task's [task_get_special_port request][getspecial] for
[TASK_BOOTSTRAP_PORT (4)][specialkind] only. The ARM64 little-endian request
uses the scalar [kernel-object mach_msg2 wrapper][miguser] with message IDs
3409 and [3509][migreply]. Its success reply contains one
[send-right descriptor][descr] and a minimal format-0 trailer. A task with
an explicitly empty source receives a null descriptor. No Apple code is
copied into this probe.

The trusted scheduler can install one inherited send source with
`mp_guestports_inherit_bootstrap`. It must name a live guest-owned
receive right, on the same private bus, with a live send reference.
The name stays guest-local. Knowing it gives no right: only a complete,
writable request addressed to the caller's own task port and empty owned
reply port can copy out a send right. Wire data must match the trap
registers. Repeated valid calls copy a reference to the same local name;
deallocating the last user ref revokes that grant without removing the
retained source. No grant is adopted, restored after external revocation,
or retargeted after receiver replacement. No request is sent to any host
Mach port. This combined copyout does not provide general send-once,
descriptor transfer, or task special-port setters.

The `--bootstrap` fixture obtains the name from the kernel reply, uses it
for two peer message exchanges and rejects the stale right after receiver
replacement. Neither fixture implements lookup inside the bootstrap
service. The public historical [bootstrap_look_up wrapper][lookupexample]
uses a separate launchd protocol. A trace from the intended Apple
libxpc/launchd build is needed before attempting that protocol, including
request/reply descriptors, rights, audit trailers and blocking semantics.
Nothing here demonstrates Apple launchd, modern lookup, an iPad boot or
live JIT.

These profiles are not Apple's launchd, dyld, XNU or a macOS boot test.
They do not model general kqueue, multi-set membership, right transfer,
dynamic service registration or lookup, complex messages, blocking waits,
MIG, or an event loop. The source links describe
the public design and ABI; the profile restrictions are MacPad's own.

[ondemand]: https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html
[reset]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/core.c#L6279-L6290
[release]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/mach_kernelrpc.c#L185-L209
[closeport]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_right.c#L1306-L1359
[dead]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_right.c#L1024-L1037
[last]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_right.c#L1134-L1167
[same]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_object.c#L809-L838
[change]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L775-L824
[poll]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L545-L562
[syscalls]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L543-L544
[close]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L51
[event]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/event.h#L77-L103
[receipt]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_event.c#L8190-L8219
[timeout]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_event.c#L8459-L8488
[note]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_pset.c#L1110-L1120
[service]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/core.c#L6338-L6348
[runtime]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L723-L760
[register]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/src/runtime.c#L693-L722
[move]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/mach_port.c#L1381-L1457
[receive]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/ipc/ipc_mqueue.c#L931-L972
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
[bootstrapinit]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/liblaunch/libbootstrap.c#L37-L44
[getspecial]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/task.defs#L195-L208
[specialkind]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/task_special_ports.h#L74-L79
[miguser]: https://github.com/apple-oss-distributions/bootstrap_cmds/blob/main/migcom.tproj/user.c#L187-L207
[migreply]: https://github.com/apple-oss-distributions/bootstrap_cmds/blob/main/migcom.tproj/server.c#L541-L548
[descr]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/message.h#L366-L397
[lookupexample]: https://github.com/apple-oss-distributions/launchd/blob/d448a1c8f70a61202f8705f94337f686b87c30c4/liblaunch/libbootstrap.c#L172-L199
