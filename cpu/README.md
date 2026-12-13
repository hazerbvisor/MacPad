# ARM64 fixture CPU

This is a small, bounded user-mode execution engine, not a macOS boot path.
Use it with self-authored little-endian ARM64 test programs. Input is guest code, **not** a Mach-O file or host address. No host
system calls or memory accesses are forwarded from guest instructions.

## Contiguous text and arithmetic backend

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
- This API excludes guest memory operations and flag updates. Arithmetic wraps,
  W writes clear upper bits, and XZR/WZR are separate from SP.
- `mp_cpu_run_with_backend` groups straight-line arithmetic into chunks of at most
  64 instructions. The optional callback can accelerate one block or return
  zero to discard its changes and use the reference interpreter. Do not cache
  blocks by PC alone: different guest processes may map different code there.
- `mp_cpu_emit_arm64` produces a leaf function as **non-executable bytes**.
  It translates arithmetic to operations on a register bank, uses X9 and X10
  as scratch, never emits a guest branch/trap, and leaves PC to the dispatcher.
  There is no executable allocator or iPad JIT integration. Emission is not
  evidence of native execution on iPad.

## Mapped interpreter

`mp_cpu_run_mapped(&cpu, budget, fetch, read, write, context)` runs one task
against its own address space. Zero-initialize each `mp_cpu`, set PC and SP,
and retain the state and context on yields. The mapped interpreter adds:

- Unsigned-offset integer LDR/STR (1, 2, 4 or 8 bytes, little-endian), with a
  scaled 12-bit offset. Register 31 means SP for the base and ZR for data.
  SP bases require 16-byte alignment. Ordinary bases may be unaligned.
- ADR and ADRP produce 64-bit guest addresses, not host pointers. ADRP uses
  4 KiB pages even with larger guest mappings. Both wrap modulo 2^64;
  forming a value does not dereference it.
- BR, BL/BLR with X30 link, RET Xn (only RET to zero exits), SUBS/CMP
  immediate and B.cond. Flags use `nzcv` bits 31:28. This extends the CPU
  struct; rebuild callers. Existing register offsets are unchanged.

Each callback returns exactly 1 on success. Fetch is required and reads four
bytes at an aligned PC. Missing read/write callbacks fault on use. Callbacks
must check permissions over the **whole** span; a rejected write must store
nothing. A failed access, misaligned indirect target or overflowing load/store
address leaves registers and PC at the offending instruction. A mapped branch itself does not fetch:
an unmapped target faults on the next fetch. A PC without a representable
four-byte successor is rejected. Unsupported encodings stop explicitly.

These instructions are interpreted only. Thread-local system registers,
floating point, Darwin services and true process startup are not implemented.

## Verification

Run `sh cpu/test.sh` from the repository root. Only a C11 compiler is required.
Optional: `sh cpu/test.sh --arm64` additionally requires Clang, LLD and
qemu-aarch64. It statically links the translated arithmetic fixture into an
ARM64 test executable and compares the entire register bank to the interpreter.
