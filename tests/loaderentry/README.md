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
the trapping instruction, not the resume PC. No loader service is dispatched.
If the instruction budget expires, the offset is for the last retired
instruction. No absolute addresses, register values or guest strings are logged.
The negative tests alter temporary copies of these original fixtures only.
