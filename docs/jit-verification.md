# What counts as a JIT result?

**An ordinary stock iPadOS build of MacPad uses the interpreter.** Apple does not document a general-purpose JIT grant for this use. A CPU model, signed IPA, successful build, or emitted instruction buffer is not evidence of authorization or execution.

| Host | Supported interpretation |
| --- | --- |
| Apple silicon Mac | A separate native test runner may use the documented [macOS Hardened Runtime exception](https://developer.apple.com/documentation/xcode/configuring-the-hardened-runtime) for [JIT code](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.cs.allow-jit). Verify that **this** process ran translated blocks. |
| Ordinary iPad app | [Provisioning profiles](https://developer.apple.com/documentation/technotes/tn3125-inside-code-signing-provisioning-profiles) authorize entitlement claims. Adding a key to a project does not grant it. Apple's [Apple silicon guidance](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon) also distinguishes macOS-only APIs from iOS. |
| Alternative browser engine | [BrowserEngineKit](https://developer.apple.com/documentation/browserenginekit/creating-browser-extensions-in-xcode) describes JIT for website scripts in a web content extension, subject to [specific eligibility](https://developer.apple.com/support/alternative-browser-engines/). That is not permission to translate macOS programs. |

## Separate native smoke test

On an authorized native arm64 Mac, from the repository root:

```sh
sh cpu/test.sh
sh jitnative/test.sh --require
```

The second command requires the native backend. Its 128 synthetic executions
check arithmetic and register state at a guest store fault. They do **not**
run the linked guest below. Hosted CI runs the portable checks only; it does not retry native execution. A green workflow alone is not live JIT evidence.

## Linked guest: two different tests

Both tests use the [original SDK-free fixture](../fixtures/dynamic/README.md):
`mp-probe` and `libMacPadProbe.dylib`. The host harness maps both as guest data.
Never launch the images as host processes or load the library into the host.
The interpreter still handles guest branches and memory operations.

**Offline replay (hosted CI).** Linux links the images and captures guest
arithmetic blocks in `blocks.hex`. The arm64 Mac job verifies the handoff
receipt, reproduces the trace, then runs `make test-linked-replay`. This links
the translated blocks into the test runner **before** execution. Omitting a
required block must fail even if the interpreter could produce the right answer. CI runs this against both the classic and chained linked fixtures. This is not live JIT.

**Live JIT (optional physical Mac test).** Use a native arm64 macOS process on
Apple silicon, not Rosetta, arm64e, a simulator or an iPad. The
[backend](../jitnative/mp_native.c) requires an already permitted `MAP_JIT`
mapping and per-thread JIT write protection. Apple's [platform guide](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon)
notes that the write-protection API used here is incompatible with a JIT
callback allowlist. If the host policy does not permit this path, stop.
This test does not request or change permissions.

From a fresh checkout with a C11 compiler, Clang, LLVM LLD and Python 3:

```sh
set -eu
make test-linked
build/test-linked --capture build/blocks.hex build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
digest=$(python3 fixtures/dynamic/handoff.py pack build/dynamic build/blocks.hex build/jit-replay-payload)
python3 fixtures/dynamic/handoff.py verify build/jit-replay-payload "$digest"
make test-linked-native JIT_REPLAY_PAYLOAD=build/jit-replay-payload
```

The last command compiles the [harness](../tests/dynamic/main.c) with
`MP_LINKED_NATIVE`. It reads only the two Mach-O files, **not** `blocks.hex`.
An existing verified handoff from the same revision also works: run only
the last command. For an unsupported host the runner `build/test-linked-native`
exits **77** with “no live JIT proof”; `make` reports a nonzero failure, not
necessarily 77. Do not count a skip or interpreter fallback as a pass.

Record the commit, Mac model, macOS build, toolchain and complete output.
A pass requires all of the following:

- The guest returns **42** only with the right arguments and one initializer
  run. Invalid arguments return 64; zero or repeated initialization returns
  65. A missing library is reported by install name.
- Each eligible arithmetic call agrees with the interpreter on X0–X30 and
  SP. The translated block preserves PC, NZCV and TPIDR_EL0; the dispatcher
  advances PC. Native executions must equal all calls and the sum of warm and cold slot counts, with zero declines and rejections.
- Require exit zero **and** the final `PASS: N live JIT blocks matched` line.
  The current LLVM 21 fixture trace has **15 calls** across all cases, **7**
  distinct blocks. Compare N with the capture for the same build, not a fixed
  linker-independent count. The capture alone proves no native execution.

The differential check runs two paths for comparison. It neither measures
a speedup nor establishes iPad JIT, Apple's dyld or a macOS desktop.

## Timing protocol (not a measured result)

1. Follow [Apple's performance-test guidance](https://developer.apple.com/documentation/xcode/writing-and-running-performance-tests). Use one optimized build without debugging, instrumentation or sanitizers. Record commit, hardware, OS, compiler flags, power and thermal state.
2. On the **same device**, compare interpreter and native dispatch on identical inputs, initial state and instruction budgets. Alternate test order. Use a monotonic clock and batches long enough to dwarf timing overhead. Verify output checksums outside the timed section.
3. Separate five or more fresh-process runs including translation from at least 30 warm repetitions reusing the same block. Report replacement-heavy workloads separately. Record native versus fallback counts, failures, median and p95 elapsed times. Report time saved as `100 × (1 − native median / interpreter median)`.
4. Report physical iPad interpreter timings separately. Never divide Mac and iPad times to estimate iPad JIT gains. Leave iPad JIT **unverified** without an authorized device run.
