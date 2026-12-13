# Pointer packets for a local fixture

One `mp_input` is a host-owned queue for one guest session. This is an
original test protocol, **not** a native input ABI. It reads no devices,
injects no system events and isn't wired to an iPad view or a macOS desktop.

Initialize with `mp_input_init` (focused, no buttons held, position 0,0).
Serialize calls. Submit normalized, top-left-origin coordinates with
`mp_input_move`; finite values clamp to [0,1] and round to the nearest
16-bit unsigned level. Button transitions use the most recent accepted
position. On focus loss, call `mp_input_focus(q, 0)` and continue draining;
it replaces the entire backlog with one **CANCEL**. The receiver must clear
every held button and abandon any drag. Refocusing doesn't remove a pending
cancel. Duplicate press/release transitions are errors.

Each successful `mp_input_copy` writes one 16-byte record, little-endian:

| Offset | Content |
| --- | --- |
| 0–7 | Nonzero sequence number, increasing within this session |
| 8–9, 10–11 | X, Y (UNORM16) |
| 12 | 1 move, 2 down, 3 up, 4 cancel |
| 13 | Button 1–5 for transitions, otherwise 0 |
| 14 | Held mask after the event (button 1 is bit 0) |
| 15 | Reserved, zero |

Only consecutive pending moves coalesce. Coalescing and cancellation can
leave gaps in sequence numbers. Each accepted press reserves queue space and
a sequence number for its release. One more number is reserved for focus
loss. FULL and EXHAUSTED reject the new event without changing state.
Drain before retrying a full queue. Sequence numbers never wrap: after
exhaustion, release/cancel, drain and start a new session.

The caller supplies a checked, all-or-nothing guest write callback. A result
other than exactly 1 leaves the packet pending. Never reset the session or
retain packet pointers during that callback. No queue bytes are guest pointers.

Run `sh guestinput/test.sh` for queue pressure (1,056 events), coalescing,
focus loss at capacity, invalid input, sequence exhaustion, re-entry and
mapped-memory retry. An original six-instruction fixture reads two packets
from RW memory and sums the coordinates. Both the interpreter and replay
must agree, with exactly one arithmetic block accepted per packet. A C
double is labeled explicitly. ARM64 hosts also run the generated, statically
linked arithmetic leaf; cross-test with `sh guestinput/test.sh --qemu`
and the same `AARCH64_CC` and `QEMU` options as `jitreplay/test.sh`.
No executable memory is allocated by this module.
