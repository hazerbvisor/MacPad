# Offline ARM64 differential checks

Run `sh jitverify/test.sh` with a C11 compiler. The generator creates 128 seeded
arithmetic blocks (1–64 instructions twice) and 68 single-instruction cases.
The latter check the interpreter against independent expected answers for
wraparound, overlapping operands, zero registers vs. SP, W-register narrowing,
shifted immediates and wide-move lanes. The 24 unshifted logical cases include all four
input bit pairs in each nibble of AND, ORR and EOR for both W and X widths,
plus each zero-register position. A further 16 full-length blocks include
pure and mixed logical operations and cover all initial NZCV combinations.

Twelve of the single-instruction cases check LSL boundaries, including W #31
and X #63, aliased inputs and zero registers. An additional 18 blocks retain
16 separate results each, covering all 288 valid AND/ORR/EOR width and LSL
amount combinations against independent unsigned C calculations.

All 230 cases compare direct emission with the data cache on initial lookup
and repeat. The generator also tries 32 excluded instructions in each of
three locations in a previously cached block. These include flag-setting,
inverted, non-LSL, reserved W shift amounts and immediate forms. Each must fail without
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
must preserve PC. A guest mismatch returns 1–200 for the original corpus,
221–232 for the LSL boundaries or 233–250 for an LSL sweep block.

The linked harness seeds host x19–x28 and d8–d15 (the preserved low halves
of v8–v15) with distinct 64-bit values. It keeps x29 as a real frame pointer
and records the expected frame address separately from the stack. After each
leaf it checks SP and x29 against that address, then verifies all sentinels.
On a normal return, codes 201–211 indicate x19–x29, 212 indicates SP and
213–220 indicate d8–d15. It never sets the platform-reserved x18.

This is a little-endian, offline code-generator test. No live code installation,
JIT permission, guest dynamic linking or iPad execution is exercised.
