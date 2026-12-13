# Original Mach-O linker entry test

Run `make test-loader-entry` with the same Clang and LLD toolchain as
[`make test-linked`](../../fixtures/dynamic/README.md). Python 3 generates
the original loader fixture's Mach-O envelope. No SDK, signing, Apple binaries,
or host JIT permissions are required.

The harness maps two original ARM64 Mach-O files. It selects the loader's
mapped entry, not the application's `LC_MAIN` or the earlier synthetic ROM.
The application supplies only its mapped Mach-O header. The interpreter's
initial input is guest PC and SP; X0–X3 are deliberately poisoned. The
original loader instructions must read the header and the argument,
environment and Apple vectors from guest memory. A clean return of 42 and
the original SP are required. A bad header pointer may be rejected by the
probe or fault at the loader's mapped text; a corrupt environment delimiter
must be rejected by the guest. No test may execute more than 1024 guest
instructions.

This exercises the startup boundary and loader input shape. It does not
resolve system imports, exercise Apple's dyld, start launchd, validate an
iPad install, or boot macOS. The checked fixture format is intentionally
narrow; see [the actual boot criteria](../../docs/bringup.md).

## Transfer into the original application

`make test-loader-transfer` builds a second loader variant and an
original SDK-free app. Guest loader code reads the application header,
finds `LC_MAIN` and branches to that entry. The harness allows the app's
text to execute only after that transition. The app independently checks
its initial arguments, invokes `svc #0x80` for a Darwin-shaped write of
one byte, checks the success flags and returned count, then asks the
virtual runtime to exit with 42. The harness requires the two traps to
come from app text in that order, with exactly the expected byte in a
private buffer. The app never writes to the host terminal or calls a
host exit routine. All instructions still run inside the fixed budget.

This verifies a normal entry handoff and two implemented call behaviors.
It does not establish real dynamic imports, Darwin services, or support
for Apple's dyld.

### Finding the first stop

The transfer test reports the first failing operation by class and byte
offset from the relevant image base (`loader+...` or `app+...`), or
`outside` for a PC outside both text sections. A service failure identifies
the trapping instruction, not the resume PC. By default the test dispatches
no loader service.
If the instruction budget expires, the offset is for the last retired
instruction. No absolute addresses, register values or guest strings are logged.
The negative tests alter temporary copies of these original fixtures only.

### Optional startup clock and trace

`make test-loader-transfer` also runs an explicitly enabled
`--boot-clock` variant of the same test at both app offsets. The guest
samples the [virtual clock](../../clockpage/README.md) and submits one
[private event](../../bootsvc/README.md) before it can enter app text.
The handler reserves the guest clock page, permits only exact data reads,
routes each SVC once and disables both loader services on handoff.
Only W16 = −3, then X16 = 179 with event 0x1f070034 and four zero arguments,
are allowed. Checks include the guest's continuous tick sum across a 32-bit
rollover, two trace-enable reads, and an event timestamp in absolute ticks.
The test observes the sum in X19 by convention of this fixture only.

This models the ordering of [dyld startup][start], the [marker ID][marker]
and the [two][first] [trace checks][second] for a fixed virtual clock with
tracing enabled. The malformed-frame checks still fail before the clock
path. It does not run Apple's loader or combine this path with self-rebasing.

[start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp
[marker]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/Tracing.h#L60-L77
[first]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/Tracing.cpp#L127-L133
[second]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/wrappers/kdebug_trace.c#L156-L164
