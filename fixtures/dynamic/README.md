# Private dylib probe

From the repository root, with Clang and LLVM LLD on PATH:

```sh
sh fixtures/dynamic/build.sh build/dynamic
```

Set `CLANG` to the Clang executable and `LD64` to `ld64.lld` or `lld` if needed.
Use LLVM LLD on both macOS and Linux: the test deliberately has no SDK,
libSystem, or other Apple library dependency. The build produces two real
ARM64 Mach-O images from the assembly sources, not a hand-encoded header.
Keep these generated files under `build/`. They are **guest test data**;
do not launch them as host processes.

- `mp-probe` has an `LC_MAIN` entry and one `LC_LOAD_DYLIB` dependency,
  `@executable_path/libMacPadProbe.dylib`. The entry receives argc in X0,
  a guest pointer to argv in X1, and a writable 16-byte-aligned stack.
  Pass `{"mp-probe", "7", NULL}`. An incorrect argc, missing second
  argument, incorrect second string or missing null sentinel returns 64
  when the containing guest memory is readable.
- Run the initializer of `libMacPadProbe.dylib` once before the entry.
  The exported `_mp_accumulate`
  checks that the counter is exactly one; otherwise it returns 65.
- The executable calls the export indirectly via a non-lazy GOT binding.
  Its input is the parsed digit, not an address. The result is **42**
  (7 + 35). Missing the dylib must instead fail at load time with the
  dependency name, not return a substitute value.

To inspect the executable's binding and the library's initializer independently:

```sh
llvm-objdump --macho --dylibs-used --bind --rebase --exports-trie \
    build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
```

## Classic and chained modes

The default build targets macOS 11 and uses `-no_fixup_chains` for the
classic dyld-info streams and rebased `__mod_init_func` pointer. To build a
second pair in a separate directory, use this from the repository root:

```sh
sh fixtures/dynamic/build.sh build/dynamic-chained --chained
llvm-objdump --macho --chained-fixups --exports-trie --private-headers \
    build/dynamic-chained/mp-probe build/dynamic-chained/libMacPadProbe.dylib
```

`make test-linked-chained` builds and checks this variant with the guest
interpreter. It targets macOS 12 with LLVM LLD's `-fixup_chains`. Both
images must use `LC_DYLD_CHAINED_FIXUPS` and `LC_DYLD_EXPORTS_TRIE`.
With LLVM 21 the executable imports `_mp_accumulate` via the first library
ordinal (import format 1, non-weak, no addend). Its GOT uses a 64-bit bind.
LLD stores the constructor as a 32-bit offset in `__TEXT,__init_offsets`.
The constructor follows two adjacent 64-bit pointers in `__DATA,__data`
to the counter. They share one chain (pointer format 2, next stride 2 in
four-byte units). The exported function uses the verified counter in an
shifted EOR to compute 35. A missing rebase or a wrong result fails the probe.

These original fixtures test narrow linker contracts. Neither runs Apple's
dyld, uses a shared cache or proves system application compatibility.

## Offline ARM64 replay handoff

Run these in the same checkout on the Linux producer. Use a **new** output
directory. The trace comes from the interpreter; it is not native code.

```sh
set -eu
make test-linked
build/test-linked --capture build/blocks.hex build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
digest=$(python3 fixtures/dynamic/handoff.py pack build/dynamic build/blocks.hex build/jit-replay-payload)
printf 'replay_digest=%s\n' "$digest" >> "$GITHUB_OUTPUT"
```

Upload only the contents of `build/jit-replay-payload/`. Forward the step's
`replay_digest` as a job output, **not** inside the artifact. On the arm64
Mac, check out the same commit, download this run's artifact into a fresh
directory and set `REPLAY_DIGEST` from that job output. Before generating
or compiling any translated leaves:

```sh
set -eu
dir=build/jit-replay-payload
python3 fixtures/dynamic/handoff.py verify "$dir" "$REPLAY_DIGEST"
make build/test-linked
build/test-linked --capture build/recheck.hex "$dir/mp-probe" "$dir/libMacPadProbe.dylib"
cmp "$dir/blocks.hex" build/recheck.hex
```

For chained replay use a **separate** receipt and new directory. Capture
with `build/test-linked --expect-chained --capture build/chained-blocks.hex`
followed by the paths to the chained executable and dylib. Use that trace
and image directory in `pack`. On the consumer, verify that receipt and
re-capture with the same `--expect-chained` flag before comparing traces.
For example, on an arm64 Mac after verifying the two payloads:

```sh
make test-linked-replay
make test-linked-replay JIT_REPLAY_PAYLOAD=build/jit-replay-payload-chained LINKED_EXPECT=--expect-chained
```

The receipt hashes three SHA-256 checksum lines in this order: `mp-probe`,
`libMacPadProbe.dylib`, `blocks.hex` (lowercase hex, two spaces, basename,
LF). It is independent of ZIP metadata and is **not** an archive digest or
a signature. Each trace line is 1–64 instructions in lowercase byte order
hex with LF, including repeated blocks, at most 1,024 lines. Verification
checks the file set, formats and bytes; recapture checks sequence and provenance
against the same guest inputs. Only the translated, statically linked test
harness runs natively. Neither guest file is launched. This is not live JIT,
an entitlement check, an iPad result or a speed measurement.
