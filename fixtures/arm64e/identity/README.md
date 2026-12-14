# Pinned first instruction of our classic-linker fixture

This optional test is for the original seven-segment [loader fixture](../LOADER.md).
Build it with classic ld64 956.6 (conda-forge build `llvm21_1_he9ccf5d_7`) and
LLVM MC 24.0.0 snapshot `f08b8b0ace1f` selected through `APPLE_LD` and `LLVM_MC`.
It uses the builder's unchanged, deterministic output. Different tool versions
can legitimately produce different bytes and are refused by this specific test.

```sh
sh fixtures/arm64e/build-loader.sh build/arm64e-profile7 --profile7
sh fixtures/arm64e/identity/test.sh build/arm64e-profile7/mp-arm64e-loader
```

The fixed pin is the entire 116,008-byte file's SHA-256. A matching UUID, a
matching opcode or an inspection report cannot grant access. The extractor
checks the pin before verifying the linked entry in its original RX code
section, then copies just the unchanged first instruction from the same
immutable read. It tests mutation near the header, both instructions,
all five pointer slots, TPRO data, linkedit and tail, plus truncation and
added bytes. The test does not launch or map the Mach-O.

The mapped interpreter receives just that one word and an instruction
budget of one, with no guest data, relocation, service, or JIT callbacks.
It must zero-extend W0 = 42, leave other registers unchanged and advance
the PC by four at each of two slides. It never fetches the following RET.
MOV is common A64, not a pointer-authentication instruction.

This test-only path changes neither public image mappers, the boot route,
nor the separate `entryproof` admission policy. The interpreted instruction
does not establish a macOS boot, PAC execution or signing approval.
Use only this original fixture, not any macOS system loader.
