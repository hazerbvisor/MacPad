# Diagnostic: original ARM64e dylinker fixture

`build-loader.sh` asks the selected Apple linker to link our own
`main.s` with `-dylinker -fixup_chains`. This is a separate test from
the LLD executable fixture. All paths it writes are under the output
directory. The linker identity string `/usr/lib/dyld` is only metadata;
the system path is never opened or written. No system files or libraries
are linked into the output. We do not rewrite the output's header, run
the output, or relax signing checks or any runtime admission rule.

```sh
# On an authorized Mac with a selected Xcode:
xcodebuild -version
sh fixtures/arm64e/build-loader.sh build/arm64e-loader
```

Optionally set `DEVELOPER_DIR` to an installed Xcode, or `APPLE_LD` and
`CLANG` to already installed Apple tools. `MACPAD_LD_CLASSIC=1` selects
classic ld explicitly where Xcode still provides it. Apple [removed
`-ld_classic` in Xcode 27][xcode27]. The script does not install or switch
the system's toolchain. Missing Xcode on Linux or an explicit diagnostic
that the linker does not support the requested mode prints `SKIP`.
Any other tool failure or unexpected output shape fails with no new fixture.

A pass means that the linker's untouched output has all three properties:

* arm64e ptrauth ABI v0 (`0x80000002`) thin `MH_DYLINKER`.
* `LC_UNIXTHREAD` with ARM_THREAD_STATE64 pointing to the original
  two-instruction function, plus `LC_ID_DYLINKER`, not `LC_MAIN`.
* A bounded 16 KiB USERLAND24 chain (format 12), no imports, one plain
  rebase and one IA address-diverse rebase (0x1234) to that function.

Published [Apple classic ld source][source] implements the dylinker role,
thread state and chained fixups. The script determines which combination
the installed linker actually accepts. LLVM LLD 24.0.0 snapshot
`f08b8b0ace1f` reports that `-dylinker` is not implemented; its output
has `MH_EXECUTE`, subtype v1, `LC_MAIN` and `LC_LOAD_DYLINKER`, even
though the fixup words themselves use format 12. It is not a substitute
for the v0 loader fixture.

Even a pass does not establish the seven-segment production loader
profile, a real macOS guest boot, or any signing approval.

[xcode27]: https://developer.apple.com/documentation/xcode-release-notes/xcode-27-release-notes
[source]: https://github.com/apple-oss-distributions/ld64/tree/main/src/ld

## Optional seven-segment check

A separate source-derived profile reproduces the observed segment layout
and five page starts without copying a production loader. Build it with
`sh fixtures/arm64e/build-loader.sh build/arm64e-loader --profile7`.
This mode requires a native C compiler as well as classic-compatible ld.
It was verified with the [Linux port of classic Apple ld64 956.6][port]:
both the independent verifier and MacPad's own C profiler/census pass
with 5 page starts, 3 plain rebases, and 2 IA authenticated rebases.
The C census also rejects truncation and a bind substituted on each page.
Repeat links with the same linker and output basename were byte-identical.

`__TEXT` contains only the original return-42 function.
`__DATA_CONST`, `__AUTH_CONST`, `__DATA`, and `__DATA_DIRTY` have
1, 2, 1, and 1 pages of relative rebases to it. The linker marks
`__TPRO_CONST` SG_NORELOC based on a literal with no relocations.
`__LINKEDIT` has no chain starts. These are test inputs, not Apple bytes,
and this test does not inspect a production loader or execute the fixture.

[port]: https://anaconda.org/conda-forge/ld64_osx-arm64

## Opt-in guest self-rebase

`sh fixtures/arm64e/build-loader.sh build/self7 --self-rebase7` uses
[our assembly](self-rebase7.s), **not** the return-42 entry from
`--profile7`. It preserves the seven-segment layout and lets the linker
supply all five original chain words, the starts table and the thread PC.
The builder checks this variant's exact code digest, layout and census; it
does not run the output. The old profiles still require their original
two instructions.

The guest is limited to this fixture: a nonzero 16 KiB-aligned slide in
the lower 48 bits, entry at +0x1000, no binds or tags, one slot per
populated page. It bounds the load commands and fixups, walks the four
segment records and validates all five raw words before either PACIA or
any store. For each authenticated word it derives the address-diverse
modifier from that slot's guest VA and the word's discriminator. It emits
two `pacia x16, x17` instructions for **synthetic guest IA** and five
eight-byte stores, then checks all five readbacks. A normal return of 42
means this guest check passed; 64 means rejection. The five stores are not
an atomic transaction. An access fault after an earlier successful store
requires discarding the temporary guest mapping, not resuming from scratch
against partially rebased data.

No real loader, host signing key, platform entitlement or native execution
is involved. A fixture pass is not a macOS boot.

### Opt-in guest read-only transition

`sh fixtures/arm64e/build-loader.sh build/seal7 --self-seal7` selects a
separate, code-pinned continuation. Before any stores the guest checks
`SG_READ_ONLY` on `__DATA_CONST`. After the same five stores it reads
the checked segment's address and size from the mapped command and issues
`svc #0x80` for a guest-only read-only request (X16=74, X2=1). It requires
carry cleared and X0=X1=0, then rereads all five words. Here success is
**not** a return: the deliberate sixth store at +0x14d8 must fault with
X0=42 and leave the first slot unchanged. If that store retires the guest
returns 64. An earlier fault is not evidence of successful protection.

### Consume a signed rebase in guest code

`sh fixtures/arm64e/build-loader.sh build/call7 --self-call7` links a
distinct `_bootstrap` entry at +0x1018 and preserves the five relocation
targets at +0x1000. After the guest protection request and five readbacks
it reloads X16 from the first authenticated slot, reconstructs X17, and
tail-branches with `braa x16, x17` at +0x1500. Only a checked guest branch
may reach the six-instruction `_main` at +0x1000. That function rereads the
sealed plain slot, compares it to its own guest PC and returns 42 at +0x1014.
This variant tests the transfer instead of the deliberate denied store;
`--self-seal7` remains the independent negative control. As with PACIA,
BRAA is for the restricted test adapter only. No native branch, host
pointer, Apple guest image or system call is involved.
