# Optional mapped ARM64 dispatch benchmark

From the repository root:

- `sh jitbench/test.sh --portable` compares the mapped interpreter with a
  counting callback that always declines. It never creates a native runner.
- `sh jitbench/test.sh` also tries the existing macOS ARM64 native backend.
  Other hosts still run both portable paths and print `jit=off` with a reason.

Use the same host, compiler and optimization flags for comparisons. Do not
use sanitizer timings for performance claims. No permission changes are made.

## Reading a row

Each trial feeds identical code and register inputs to each enabled path.
The observer's time includes block gathering, dispatch, counting and
**interpreting the declined block**. `observer_paired_delta_pct` is the median
of `100 * (observer_ns / interpreter_ns - 1)` across matched trials. It is
not a JIT measurement or an estimate of native performance.

After one warm-up, nine samples rotate path order. The median times use
`CLOCK_MONOTONIC` around mapped execution, including fetch and dispatch but
excluding backend creation, input generation and result checks.

Every run must exit on RET after 131,073 fetches, agree with an untimed
arithmetic oracle on all registers, PC, SP, NZCV and TPIDR_EL0, and offer
exactly the expected number and size of arithmetic blocks when using a hook.
The checksum folds verified X0/X2 outputs across all ten interpreter runs,
including warm-up. A failed check or clock error suppresses the entire report.

Native timing appears only if all arithmetic callbacks succeeded on **every**
pass of that workload and the native execution counter increased by exactly
the accepted block count. Partial coverage suppresses the native timing;
a counter mismatch fails the test. CBNZ and RET remain interpreted.

## Workloads

- `loop3`, `loop31`, `loop63`: repeated arithmetic blocks of 3, 31 or 63
  words, followed by an interpreted loop branch. Smaller blocks produce
  more callbacks for the fixed instruction budget.
- `repeat31` and `distinct31`: equal-size linear streams of 4,096 blocks,
  each with a branch to the next instruction. The first reuses identical
  arithmetic bytes and must produce the same checksum as `loop31`. The
  second uses unique immediates per block and trial to exercise cold keys
  when native dispatch is available. This is not a cache-miss counter.

Inputs change each trial, including unsigned wraparound. These synthetic
workloads do not measure macOS startup, apps, GPU or iPad performance.
