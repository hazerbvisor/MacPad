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
