# Offline replay of linked fixture arithmetic

This test uses the same ARM64 translator as the CPU backend, but **does not
allocate executable memory or enable live JIT**. Only the offline generator
calls the emitter. The ordinary toolchain compiles its outputs into a fresh
ARM64 test executable, never into the guest or the iPad application.

From the repository root, with a trace from the project's own linked probe:

```sh
d=$(mktemp -d)
cc -std=c11 cpu/mp_cpu.c jitreplay/generate.c -o "$d/gen"
"$d/gen" build/blocks.hex "$d/blocks.S" "$d/table.c"
```

Build the replay harness with `-Ijitreplay jitreplay/mp_replay.c` and **both**
outputs from the same invocation. The generator requires fresh output paths.
Each line is 4–256 guest bytes, a multiple of four, in guest memory order,
lowercase hexadecimal with final LF. Empty or partial records, non-arithmetic
instructions, >1024 lines, and >128 distinct blocks reject the whole trace.
First-seen order is stable. No input text is copied into assembly; each leaf
comes exclusively from `mp_cpu_emit_arm64`.

Pass `mp_replay_backend` and a pointer to a zeroed `mp_replay_stats` as the CPU
backend and context. Exact byte-and-length matches call statically linked
leaves over CPU scratch state. Unknown keys fall back to the interpreter;
the integration test should require nonzero accepted and zero declined.
No PC is needed because these arithmetic leaves are position-independent.
The CPU retains control flow, guest memory access and budget accounting.

`sh jitreplay/test.sh` tests validation, determinism, key matching and fallback
on any build host, using explicitly labeled C test doubles. On ARM64 hosts it
also runs the generated assembly. For a Linux cross-test use
`sh jitreplay/test.sh --qemu` with `AARCH64_CC` (static cross compiler) and
`QEMU` (qemu-aarch64) if different from the defaults. This is a correctness
check, not an on-device performance measurement.
