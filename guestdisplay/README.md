# Guest display port

`sh guestdisplay/test.sh` runs an original ARM64 fixture in the mapped interpreter.
It reads a checked [pointer packet](../guestinput/) and writes four opaque pixels:
two UNORM16 coordinates (low byte in R, high byte in G), a held-button mask
and the low byte of the event sequence. The two rows are eight bytes each,
sixteen bytes apart with **unmapped** padding. The host checks every packed
byte on move, button down, redraw and focus cancellation.

During the third draw the host invalidates the generation after the guest
has drawn but before publication. The stale publication must not yield a
frame. The test overwrites both guest rows with poison and supplies **no new
input**. A guest branch returns to QUERY, then repaints both rows and publishes
a fresh frame. The fixture is bounded to two attempts per draw and 44 guest
instructions, with no retry loop in the host dispatcher.

## Private register protocol

A host fixture routes `svc #0x80` to `mp_display_dispatch` for these two X16 values.
The host, never the register bank, selects the scheduled task ID and that
task's checked read callback. The fixture uses `mp_guestdata_read`; the port
itself is independent of the backing memory implementation.

| X16 | X1 | X2 | X3 | X4 | X5 |
| --- | --- | --- | --- | --- | --- |
| QUERY 0x4401 (output on success) | generation | last accepted ID, initially 0 | width | height | RGBA8 = 1 |
| PUBLISH 0x4402 (input) | generation | increasing nonzero ID | pixel VA | byte stride | RGBA8 = 1 |

X0 is the [status](mp_display.h) for both calls. Failed calls change only X0.
PUBLISH copies a **whole frame** using the [bounded queue](../surfaces/):
no borrowed guest pointers, dirty rectangles or padding. Retry BUSY only
after the consumer makes space. For STALE, query again and repaint. Never
wrap an ID; the host must advance the generation at ID exhaustion. A producer
that does not own the display cannot query it or cause guest memory reads.

## Host lifecycle

* Serialize the calls and completion handling on one owner. Keep mappings and
  registers stable during the synchronous copy. Use unique nonzero task IDs.
* Configure on resize, resume or reassignment, even at the same dimensions.
  Disconnect on suspension, owner exit or fault. These operations discard
  unacquired frames and invalidate eligibility, not held storage. Check the
  return status before proceeding. If invalidation fails, stop presenting and
  drain before destroying the session. Hide any already displayed image on
  disconnect; the port cannot retract a drawable already sent to the GPU.
* Acquire the newest pending frame. Check `mp_display_current` just before
  presentation; an older acquisition never becomes eligible again. Release
  every acquired generation/ID pair exactly once after its last reader,
  including obsolete pairs. Retry destruction after outstanding releases.

This is a standalone MacPad fixture service, **not** IOSurface, WindowServer
or a Darwin ABI. It does not install an OS service, receive hardware input,
run the iPad app or drive a Metal drawable. Wiring a guest display producer
to a session and measuring real presentation remain separate work.
