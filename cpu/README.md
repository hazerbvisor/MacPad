# ARM64 fixture CPU

This is a small, bounded user-mode execution engine, not a macOS boot path.
Use it with self-authored little-endian ARM64 test programs. The input is a
contiguous guest text segment, **not** a Mach-O file or host address. No host
system calls or memory accesses are forwarded from guest instructions.

```c
mp_cpu c = { .pc = 0x100000200ULL };
mp_cpu_stop stop = mp_cpu_run(&c, text, text_size, c.pc, 1000);
```

Keep the original text base unchanged when resuming. On `MP_CPU_SVC`, inspect
the guest registers, dispatch to a virtual service, set the result and resume
from the already-advanced PC. `ret` with X30 equal to zero is a synthetic exit
at the current PC; other returns branch to X30. Invalid fetches and unsupported
encodings stop before executing the instruction. A budget counts instructions,
not elapsed time; if it expires on a branch, the new PC is checked at the next
fetch.

- Implements W/X MOVZ, MOVN, MOVK, MOV register, ADD/SUB immediate (including SP),
  unshifted register ADD/SUB, B, CBZ/CBNZ, RET X30, NOP and SVC #0x80.
- No general memory instructions, flags, floating point, system registers or
  real Darwin system calls yet. Arithmetic wraps, W writes clear upper bits,
  and XZR/WZR are separate from SP.
- `mp_cpu_run_with_backend` groups straight-line arithmetic into chunks of at most
  64 instructions. The optional callback can accelerate one block or return
  zero to discard its changes and use the reference interpreter. Do not cache
  blocks by PC alone: different guest processes may map different code there.
- `mp_cpu_emit_arm64` produces a leaf function as **non-executable bytes**.
  It translates arithmetic to operations on a register bank, uses X9 and X10
  as scratch, never emits a guest branch/trap, and leaves PC to the dispatcher.
  There is no executable allocator or iPad JIT integration. Emission is not
  evidence of native execution on iPad.

Run `sh cpu/test.sh` from the repository root. Only a C11 compiler is required.
Optional: `sh cpu/test.sh --arm64` additionally requires Clang, LLD and
qemu-aarch64. It statically links the translated arithmetic fixture into an
ARM64 test executable and compares the entire register bank to the interpreter.
