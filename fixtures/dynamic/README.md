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
- `libMacPadProbe.dylib` has a rebased `__mod_init_func` pointer. Run
  its initializer once before the entry. The exported `_mp_accumulate`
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

This tests one small classic dyld-info binding contract. It does not run
Apple's dyld, use a shared cache or prove system application compatibility.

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

The receipt hashes three SHA-256 checksum lines in this order: `mp-probe`,
`libMacPadProbe.dylib`, `blocks.hex` (lowercase hex, two spaces, basename,
LF). It is independent of ZIP metadata and is **not** an archive digest or
a signature. Each trace line is 1–64 instructions in lowercase byte order
hex with LF, including repeated blocks, at most 1,024 lines. Verification
checks the file set, formats and bytes; recapture checks sequence and provenance
against the same guest inputs. Only the translated, statically linked test
harness runs natively. Neither guest file is launched. This is not live JIT,
an entitlement check, an iPad result or a speed measurement.
