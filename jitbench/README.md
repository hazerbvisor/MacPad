# Mapped ARM64 arithmetic benchmark

Run `sh jitbench/test.sh` from the repository root. Use an optimized build
without sanitizers for timings. This host-only test uses the existing native
backend as provided; it does not change host permissions.

Both paths use the same 4,096-iteration loop: 15 pairs of dependent additions,
a decrement, a conditional branch and, at the end, a return. Each sample must
fetch 131,073 instructions and produce the exact expected register values and
exit state. The benchmark discards one warm-up run per path, alternates run
order and reports median monotonic wall time across seven samples. Times
include fetching and dispatch, not backend creation or the final result check.

A second timing is reported only if the native backend actually handles all
126,976 arithmetic instructions and records 4,096 block executions on every pass. Branches and the final return
remain interpreted. Unavailable or partial acceleration reports `jit=off`
and no native timing. Incorrect results or a clock failure fail the test.

This is a warm microbenchmark, not a macOS startup, app, GPU or iPad result.
Do not extrapolate its ratio to another device or workload.
