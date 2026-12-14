# Serialized loader-to-process dispatch

Run `sh tests/bootcombined/test.sh` with Clang, LLD and Python 3. This links
the existing startup and chain-walker assembly into **one original guest
loader**. It does not run Apple code, open any guest path on the host,
or provide macOS boot evidence.

The route also supports opt-in [guest service endpoints](../guestports/).
After handoff an app can create a private receive right, request a send
grant and exchange nonblocking inline messages. The loader cannot use
these calls, and the ordinary app profile remains unchanged by default.

## Caller contract

Use [mp_bootroute.h](mp_bootroute.h) after mapping an original bootstrap
loader and a separate, sealed, import-free app. Build the guest startup
stack with the app's mapped header, not a host pointer. Pass their borrowed
storage and a private IPC bus to `mp_bootroute_open`. It verifies that all
ranges (including PAGEZERO, both 16 KiB communication pages, the stack and
any explicitly reserved empty region) are disjoint. It validates the first
frame and inventories the still-encoded, 16 KiB chained-pointer profile.
The CPU starts at the loader's own slid LC_UNIXTHREAD. No host continuation
writes the app PC or sets app arguments.

Call `mp_bootroute_next` with a nonzero instruction budget per slice and
a separate total limit. The optional arithmetic backend uses the mapped
CPU contract. Each event reports its origin, exact guest PC, any denied
access and full X16 for a service stop. A service is already dispatched:
do **not** advance the PC, retry the call, or forward it to another ABI.

- LIMIT leaves the next PC available. RESUME reports the retired trap PC,
  not the subsequent PC, even for a guest errno.
- HANDOFF is returned only at the app's first instruction boundary. A
  denied loader fetch there is rechecked against the independent LC_MAIN,
  live task/reply names, guest seal, stack, and X0–X3. The map changes
  only after the CPU stops, never during backend lookahead. The next slice
  fetches from app text; loader services and loader writes are closed.
- All other stops (including guest exit) are final. The first failure stays
  available until `mp_bootroute_close`, which drops the task and reply
  rights before the caller discards its own mappings and stack.

Guest stores and service copyouts are separate. A copyout targets only the
stack and cannot earn credit for a pointer fixup. The router selects by the
full guest selector; it does not use expected PC offsets, opcodes, output
values or a fixture syscall script to choose a service.

## Optional read-only file fallback

To expose [registered virtual files](../darwinfiles/) to the loader, provide
a guest directory, its direct children and an explicit empty region. These
inputs are borrowed and must stay immutable. They are not a host directory
or a shared-cache mapping. Omit all three file fields to disable this API.

Only an observed BSD 294 empty-region result (carry + ENOMEM) enables file
SVCs. Names are read only from loader bytes or the private stack. A pread
copies at most one 16 KiB page only to that stack. The host drops all file
handles and registrations on handoff or a terminal stop. The application
cannot issue file SVCs. As with any guest stack write, copied bytes are
still guest data, not confidential across the handoff.

## What the test distinguishes

Two independently linked layouts run once single-stepped and once with
backend lookahead and interpreter fallback. In the same guest, the virtual
clock and trace precede two guest pointer stores, Mach task and reply
port creation, both page-shift loads, an empty region query, read-only
protection and a guest branch to LC_MAIN. The app writes one byte to its
private virtual stream and exits. Nine stop controls per layout cover an
unknown region, unknown instruction, bad field read, sealed write, ABI
crossovers in both directions, bad arguments, missing seal and skipped
pointer store. Separate admission checks cover overlaps, a bad frame,
host-prepatched slots and a format-12 loader. The combined loader also
accepts a linked app entry at +0x1000 but refuses +0x4000, the next 16 KiB
page. Both are genuine executable section starts in our own plain fixtures;
neither changes the mapper's independent text or permission checks.

The extra `--combined-files` layout links the standalone [ARM64
probe](../darwinfiles/probe.s) into the same loader after the miss and
before sealing. It opens the directory and primary file, constructs the
split filename on its stack from the copied suffix, checks both 16 KiB
counts and compares the recorded and actual child UUIDs. The test
independently inventories both copied pages. A second suffix also works.
A missing or short member, mismatched UUID, insufficient stack, absent
registration, early open and app-origin open are all negative controls.
No mapping or signature verification is implied by reading these headers.

The sequence is informed by [standalone startup][start], not a claim that
it implements every call in that function. In particular, this fixture
**expects** [a cache miss](../bootsvc/) and does not need a shared cache.
Real mapped cache reads, memory manager initialization, authentication,
process configuration and launchd are not supplied by this dispatcher.
The [Mach](../guestinit/) and [protection](../guestprotect/) restrictions
still apply; app access is intentionally narrower than a Darwin address
space. Backend fallback is not a native JIT measurement.

[start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1358-L1444
