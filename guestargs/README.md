# SP-only ARM64 startup probe

Run `sh guestargs/test.sh` with a C11 compiler. For an independent encoding
check, run `sh guestargs/test.sh --assemble` with Clang and llvm-objcopy
on PATH (or set `CLANG` and `OBJCOPY`). No guest code runs as a host program.

The original [probe](probe.s) starts at guest `0x300000100` with X0–X3
poisoned, X30 zero, and SP at `0x700001fb0` in the 8 KiB synthetic stack.
It requires the [fixture frame](../startup/README.md) with the executable
header address `0x100000000`, mapped magic `0xfeedfacf`, argc 2, the exact
two string addresses and bytes, and all three vector terminators. It returns
42 on success or 64 on a readable malformed frame. Missing memory and
misaligned SP fault in the mapped CPU instead.

The test flips each of 67 meaningful frame bytes and four magic bytes in
isolation. The direct interpreter and a block observer that always declines
must agree; only the interpreter executes the guest instructions. The
standalone probe does not run a constructor, launch an app or load dyld.

## Constructor handoff variant

`mp_guestargs_handoff_text` shares the same frame checks. Instead of returning
42 itself, it reads a frozen descriptor at `0x300000000`: four little-endian
64-bit words holding version 1, the executable header, the constructor PC and
the application entry PC. The host must validate these targets against their
respective sealed guest text mappings before starting execution. The guest
checks the version and header and rejects zero targets. It calls the
constructor, restores SP and X30, derives X0–X3 from the initial frame and
tail-branches to the app. The unit test uses tiny original constructor and
app stubs. The 64-step unit budget is not a budget for general guest apps.
Neither variant resolves imports or reads a system image.
