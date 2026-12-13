# What counts as a JIT result?

**An ordinary stock iPadOS build of MacPad uses the interpreter.** Apple does not document a general-purpose JIT grant for this use. A CPU model, signed IPA, successful build, or emitted instruction buffer is not evidence of authorization or execution.

| Host | Supported interpretation |
| --- | --- |
| Apple silicon Mac | A separate native test runner may use the documented [macOS Hardened Runtime exception](https://developer.apple.com/documentation/xcode/configuring-the-hardened-runtime) for [JIT code](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.cs.allow-jit). Verify that **this** process ran translated blocks. |
| Ordinary iPad app | [Provisioning profiles](https://developer.apple.com/documentation/technotes/tn3125-inside-code-signing-provisioning-profiles) authorize entitlement claims. Adding a key to a project does not grant it. Apple's [Apple silicon guidance](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon) also distinguishes macOS-only APIs from iOS. |
| Alternative browser engine | [BrowserEngineKit](https://developer.apple.com/documentation/browserenginekit/creating-browser-extensions-in-xcode) describes JIT for website scripts in a web content extension, subject to [specific eligibility](https://developer.apple.com/support/alternative-browser-engines/). That is not permission to translate macOS programs. |

## Verification before timing

On an authorized native arm64 Mac, from the repository root:

```sh
sh cpu/test.sh
sh jitnative/test.sh --require
```

The second command must fail if the native backend is unavailable. Hosted CI always checks statically linked translated blocks on Apple Silicon and logs an explicit skip if live JIT is unavailable. A fallback, simulator run, or statically linked QEMU check is not a live JIT pass. Verify equal registers, PC, SP, flags, thread state and stop reasons at equivalent instruction boundaries, including unsupported instructions. Require a positive native execution count. Label this **arithmetic blocks**, not a whole-process speedup.

## Compare translated blocks inside a linked app

The hosted linked-app check builds the original SDK-free Mach-O executable and its private library, captures exact arithmetic blocks while interpreting, and checks the handoff digest. On Apple Silicon it re-captures the same sequence, uses the emitter to produce normal assembly source before execution, and links it into the test host. The test runs each translated block and compares registers and stack pointer with the interpreter at that boundary. Guest branches and memory operations still use the interpreter. The full probe must return 42 under the same constructor and argument checks; any missing translation fails the replay test even if interpreter fallback produces the correct app result.

See [build and replay commands](../fixtures/dynamic/README.md). This is end-to-end translation verification, not live JIT, a performance result, or a macOS desktop boot.

## Timing protocol (not a measured result)

1. Follow [Apple's performance-test guidance](https://developer.apple.com/documentation/xcode/writing-and-running-performance-tests). Use one optimized build without debugging, instrumentation or sanitizers. Record commit, hardware, OS, compiler flags, power and thermal state.
2. On the **same device**, compare interpreter and native dispatch on identical inputs, initial state and instruction budgets. Alternate test order. Use a monotonic clock and batches long enough to dwarf timing overhead. Verify output checksums outside the timed section.
3. Separate five or more fresh-process runs including translation from at least 30 warm repetitions reusing the same block. Report replacement-heavy workloads separately. Record native versus fallback counts, failures, median and p95 elapsed times. Report time saved as `100 × (1 − native median / interpreter median)`.
4. Report physical iPad interpreter timings separately. Never divide Mac and iPad times to estimate iPad JIT gains. Leave iPad JIT **unverified** without an authorized device run.
