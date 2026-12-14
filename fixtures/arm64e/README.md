# SDK-free ARM64e linked input

`main.s` is a self-authored test executable, **not** an Apple loader. The
assembler emits two relocations. LLVM LLD writes the final fixup chain; there
is no post-link rewriting or fallback to handwritten slot bytes.

Use a recent [Mach-O LLD](https://github.com/llvm/llvm-project/pull/234002)
and [llvm-objdump](https://github.com/llvm/llvm-project/pull/234001).
From the repo root, with the LLVM 24 tools in PATH:

```sh
LLVM_MC=llvm-mc LD64=ld64.lld LLVM_OBJDUMP=llvm-objdump \
    sh fixtures/arm64e/build.sh build/arm64e
python3 -I -B tools/macpad_preflight.py --build fixture --image build/arm64e/mp-arm64e
```

Set the tool variables to absolute paths for a non-default installation.
Without `LLVM_MC`, the script uses `CLANG` (default `clang`) to assemble.
Without `LLVM_OBJDUMP` the Python checks still run but **not** the external
cross-check. Tested with LLVM snapshot `f08b8b0ace1f` and either its assembler
or Clang 21. LLD 21.0.0 and 23.1.5 reject these relocations; llvm-objdump 21
does not decode format 12. A tool error fails the build, not a skip.

The output is a thin `MH_EXECUTE` with raw subtype `0x81000002` (ARM64e v1),
image base `0x100000000` and a two-instruction return-42 function at
`LC_MAIN` offset `0x1000`. One 16 KiB data page starts a USERLAND24 chain:

| Slot offset | Kind | Target offset | Next stride |
| --- | --- | --- | --- |
| 0x4000 | IA, address diversity, discriminator 0x1234 | 0x1000 | 1 × 8 bytes |
| 0x4008 | plain, untagged | 0x1000 | end |

`check.py` checks this narrow layout, all 128 slot bits, the absence of
imports in the chained-fixups table and the target instruction bytes.
Its negative tests flip every slot bit individually and alter or truncate the
metadata in memory. The SHA-256 printed is for identifying that build, not
a portable allowlist. This check is not a signature verifier or general
Mach-O validator. It neither signs pointers nor runs the binary. The normal
preflight must still report `unsupported-arm64e`. This fixture does **not**
represent the ARM64e v0 seven-segment `MH_DYLINKER` profile, indicate
that a host key was used, or demonstrate macOS boot.
