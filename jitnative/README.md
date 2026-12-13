# Native arithmetic verification

`sh jitnative/test.sh` and `sh jitnative/test.sh --portable` run only plain-data
slot selection, rejection and interpreter fallback checks, including on a Mac.
They do not request an executable mapping. Use this path on hosted CI.

`sh jitnative/test.sh --require` additionally requests one native runner for
an **already authorized physical Apple Silicon Mac**, in an arm64 macOS
development process with the documented thread write-protection API.
Do not use this path with a JIT callback allowlist. Apple's
[porting guidance](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon)
explains the incompatible APIs and platform restrictions. This project makes
no provisioning changes. iOS, iPadOS, Catalyst, simulators and arm64e are
not supported by this runner. A missing runner fails this test; do not retry
it on hosts known to lack support.

The live check requires 128 completed arithmetic leaves and compares each
one to the interpreter both before and after dispatch. The same guest PC
cycles through 13 byte sequences in groups of three, exercising eight slots:
43 successful misses, 85 hits. A further 132 deliberately invalid calls
must be rejected without running or changing guest registers. Counts refer
to the runner's published slots, not the separate emitter cache. Counters
saturate individually; query them on the owner thread. Creating a runner
is not evidence of execution, and this correctness test is not a benchmark.
