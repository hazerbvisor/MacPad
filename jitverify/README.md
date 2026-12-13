# Offline ARM64 differential checks

Run `sh jitverify/test.sh` with a C11 compiler. The generator uses a fixed seed
and creates 128 arithmetic blocks (1–64 instructions twice). It compares direct
emission with the data cache on both initial lookup and repeat. It also tries
18 excluded instructions in each of three locations in a previously cached
block. Each must fail, leaving the original valid translation intact.

On an arm64 Mac, the script additionally assembles and links a **normal test
executable** containing the emitted leaves and their seeded register banks.
On other hosts, that step is explicitly skipped unless requested:

```sh
CLANG=clang QEMU=qemu-aarch64 sh jitverify/test.sh --qemu
```

The QEMU route needs Clang with an AArch64 target, LLD and user-mode QEMU.
Both routes compare all register-bank bytes and two adjacent guard words
against the interpreter. The caller owns PC advancement, so the emitted leaf
must preserve PC. A mismatch returns its one-based case number (1–128).

This is a little-endian, offline code-generator test. No live code installation,
JIT permission, guest dynamic linking or iPad execution is exercised.
