# Offline ARM64 differential checks

Run `sh jitverify/test.sh` with a C11 compiler. The generator creates 128 seeded
arithmetic blocks (1–64 instructions twice) and 56 single-instruction cases.
The latter check the interpreter against independent expected answers for
wraparound, overlapping operands, zero registers vs. SP, W-register narrowing,
shifted immediates and wide-move lanes. The 24 logical cases include all four
input bit pairs in each nibble of AND, ORR and EOR for both W and X widths,
plus each zero-register position. A further 16 full-length blocks include
pure and mixed logical operations and cover all initial NZCV combinations.

All 200 cases compare direct emission with the data cache on initial lookup
and repeat. The generator also tries 30 excluded instructions in each of
three locations in a previously cached block. These include flag-setting,
inverted, shifted and immediate logical forms. Each must fail without
changing either the output buffer or the original valid translation.

On an arm64 Mac, the script additionally assembles and links a **normal test
executable** containing the emitted leaves and their seeded register banks.
On other hosts, that step is explicitly skipped unless requested:

```sh
CLANG=clang QEMU=qemu-aarch64 sh jitverify/test.sh --qemu
```

The QEMU route needs Clang with an AArch64 target, LLD and user-mode QEMU.
Both routes compare all register-bank bytes and two adjacent guard words
against the interpreter. The caller owns PC advancement, so the emitted leaf
must preserve PC. A guest mismatch returns its one-based case number (1–200).

The linked harness seeds host x19–x28 and d8–d15 (the preserved low halves
of v8–v15) with distinct 64-bit values. It keeps x29 as a real frame pointer
and records the expected frame address separately from the stack. After each
leaf it checks SP and x29 against that address, then verifies all sentinels.
On a normal return, codes 201–211 indicate x19–x29, 212 indicates SP and
213–220 indicate d8–d15. It never sets the platform-reserved x18.

This is a little-endian, offline code-generator test. No live code installation,
JIT permission, guest dynamic linking or iPad execution is exercised.
