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
  register ADD/SUB and AND/ORR/EOR, B, CBZ/CBNZ, RET X30, NOP and SVC #0x80.
  These register operations accept an optional LSL on the second source
  (0–31 for W, 0–63 for X). In those forms register 31 is ZR, never SP. Inverted
  operands, other shifts, logical immediates and flag-setting forms are
  unsupported.
- Non-flag-setting X ADD/SUB also accepts a W operand extended with UXTW
  before an optional left shift of 0–4. Here register 31 means SP as the base
  or destination, and WZR as the extended source. No other extension is
  accepted. The emitter operates on the guest's SP slot, never the host SP.
- W/X MUL returns the low product without changing flags. Register 31
  denotes ZR in every operand. MADD with a nonzero addend register, MSUB,
  widening and high products remain unsupported.
- W/X UBFM (including UBFX, UBFIZ and immediate LSL/LSR aliases) reads
  and writes only the integer bank. Register 31 means zero. SBFM, BFM,
  N/width mismatches and out-of-range W fields are rejected.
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
- [Register-offset LDRB](https://github.com/qemu/qemu/blob/v10.0.0/target/arm/tcg/a64.decode#L445-L449)
  as used by the original [cache-view guest](../tests/bootrestart/app.s).
  UXTW, LSL, SXTW and SXTX use a zero-bit shift for either S bit; the base
  can be SP and the index can be ZR. This checked model faults on address
  wrap, treating LSL as an unsigned index and SXTX as signed. No register
  writeback, sign-extending load, other width or indexed store is enabled.
- Scalar W LDR literal, observed in the [public dyld C reference](../tests/dyld-source-prefix/).
  Its signed 19-bit displacement is scaled by four from the current PC.
  One checked 4-byte data read zero-extends into Wt; WZR discards the
  value but still requires read permission. The data read never borrows
  instruction-fetch permission. No host reads or JIT emission are added.
  It leaves state unchanged on fault. X, LDRSW, SIMD and PRFM literal forms
  remain unsupported.
- W TST immediate (ANDS to WZR), needed by the [source reference's
  load-command walk](../tests/dyld-source-prefix/). N and Z reflect the
  low 32-bit AND result, and C and V are cleared. The source WZR is zero,
  not WSP. No result register, stack, memory or thread state is changed.
  Writing ANDS, X TST, reserved masks and register TST remain out of scope.
- X-register CCMP, used by the same published command-range check.
  If the old NZCV meets the encoded condition, subtract Xn−Xm and update
  NZCV without writing a result. Otherwise take the four encoded flag
  bits. XZR operands read as zero, not SP. The immediate form, W form and
  CCMN are not included; no memory access or arithmetic translation.
- Integer LDUR/STUR and pre/post-indexed LDR/STR with signed byte offsets
  from −256 to +255, for 1-, 2-, 4- and 8-byte transfers. Loads zero-extend.
  Writeback is committed only after successful access. Register writeback
  overlapping a data register, unprivileged and sign-extending forms remain
  unsupported. SP and ZR follow the unsigned-offset rules above.
- Integer W/X STP and LDP with scaled signed offsets, pre-index and post-index
  writeback. Each pair uses **one** 8- or 16-byte guest callback. A fault
  updates neither destination nor base. Non-temporal and SIMD variants,
  LDPSW, duplicate load destinations and writeback overlaps with X0–X30
  are unsupported. These fixture transactions do not model memory ordering.
- ADR and ADRP produce 64-bit guest addresses, not host pointers. ADRP uses
  4 KiB pages even with larger guest mappings. Both wrap modulo 2^64;
  forming a value does not dereference it.
- BR, BL/BLR with X30 link, RET Xn (only RET to zero exits), SUBS/CMP
  immediate or shifted register and B.cond. Flags use `nzcv` bits 31:28.
  In the shifted form, both source registers use ZR for register 31;
  W/X LSL, LSR and ASR accept shifts below the operand width. Both
  forms discard destination 31. Extended operands remain unsupported.
- Non-flag-setting W/X AND and ORR immediate, including rotated, replicated masks.
  Source register 31 is ZR; destination 31 writes WSP or SP. This covers the
  initial arm64 stack realignment in [Apple’s published entry sequence](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L85-L90).
  ORR with a zero source also covers MOV bitmask constants. Reserved
  masks, EOR immediate and flag-setting forms are rejected.
- TBZ/TBNZ test a single register bit (0–63) without touching flags or LR.
  The signed PC-relative range is −32,768 to +32,764 bytes. Only a taken
  branch checks displacement overflow; a zero displacement can loop until
  the caller’s budget expires.
- MRS/MSR TPIDR_EL0 access the opaque guest `tpidr_el0` value. MRS
  TPIDRRO_EL0 reads a **separate** `tpidrro_el0` value initialized by the
  caller for each guest thread. [ARM64 Darwin reads its thread data base
  from this register](https://github.com/apple-oss-distributions/xnu/blob/main/libsyscall/os/tsd.h#L135-L166).
  MSR TPIDRRO_EL0 is unsupported at guest EL0. No host thread register is
  accessed. A later guest load/store still needs normal memory callbacks.
  Rebuild callers for the extended struct; previous field offsets are unchanged.

Each callback returns exactly 1 on success. Fetch is required and reads four
bytes at an aligned PC. Missing read/write callbacks fault on use. Callbacks
must check permissions over the **whole** span; a rejected write must store
nothing. A failed access, misaligned indirect target or overflowing load/store
address leaves registers and PC at the offending instruction. A mapped branch itself does not fetch:
an unmapped target faults on the next fetch. A PC without a representable
four-byte successor is rejected. Unsupported encodings stop explicitly.

These additional instructions are interpreted only. Other system registers,
Darwin TLS allocation and runtime initialization, floating
point, Darwin services and true process startup are not implemented.

### Optional arithmetic backend for mapped guests

`mp_cpu_run_mapped_with_backend` accepts the usual mapped arguments followed
by an optional `mp_cpu_backend` and its own context. Passing NULL uses the
ordinary interpreter. With a backend each callback gets a temporary copy of
the CPU state at block entry and 1–64 validated arithmetic instructions
(including NOP, size in **bytes**), never a guest mapping. The backend may
pass those bytes to `mp_cpu_emit_arm64`. Exactly 1 accepts X0–X30 and SP;
any other return discards the scratch state and interprets that block instead.
PC, NZCV and both thread registers remain under the dispatcher’s control.

In this opt-in mode the dispatcher can fetch ahead within the remaining
budget. Supply stable code, serialize mapping changes, and do not inspect live
CPU state in fetch callbacks. The dispatcher never fetches beyond the first
non-arithmetic instruction or failed fetch and never refetches that boundary
word. A valid prefix retires before the fault becomes visible. Memory accesses,
branches and traps retain their interpreter checks. A backend must not modify
guest memory or retain scratch pointers. The hook allocates no executable
memory; the portable differential test uses a C backend, not a native JIT.

## Verification

Run `sh cpu/test.sh` from the repository root. Only a C11 compiler is required.
Optional: `sh cpu/test.sh --arm64` additionally requires Clang, LLD and
qemu-aarch64. It statically links the translated arithmetic fixture into an
ARM64 test executable and compares the entire register bank to the interpreter.

`sh cpu/test.sh --compiled` uses Clang and llvm-objcopy (override with
`CLANG` and `LLVM_OBJCOPY`) to compile nine freestanding C fixtures
as arm64 macOS objects and read their isolated `__TEXT,__text` sections.
The vector copy must compile to post-indexed LDR/STR; the dependency-slot
lookup must emit test-bit branches, and the aligned frame must mask SP.
The fourth fixture indexes past the arguments and walks the environment
using the [published stack convention](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/DyldProcessConfig.cpp#L154-L174);
it must use register ADD with LSL #3. The fifth walks a synthetic chain of
prevalidated plain 64-bit offset records. It extracts bits 51–62 using UBFX
and steps in four-byte units, exercising the [record layout](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/fixup-chains.h#L161-L169)
and [stride](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/MachOFile.cpp#L1565-L1571)
used in [standalone loader rebasing](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1260-L1271).
It is a CPU workload, not a general file parser or authenticated-pointer implementation.
The sixth is a **guest-only** read of the [arm64 clock capability byte](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L345-L351).
With a zero launch timestamp, [standalone startup](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1358-L1374)
requests continuous time before its first rebase.
[XNU's wrapper](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/wrappers/mach_continuous_time.c#L58-L81)
checks this byte. The test builds the address with an ORR immediate alias,
faults on the missing guest byte, and resumes with a synthetic read callback.
It does not map a commpage, read a hardware clock or establish which exact
instructions a particular dyld build uses.

The seventh compiles [our retry loop](clock_retry.c), which samples the
[virtual sleep offset](../clockpage) around the guest absolute-time trap.
Following XNU's [double-read check](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/wrappers/mach_continuous_time.c#L90-L129),
the guest must execute a 64-bit register CMP and retry when only the high
or low word changes. The handler supplies absolute ticks, not the sum.
The test does not read host clocks or run native guest code.

The eighth indexes [segment offsets](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/MachOFile.cpp#L1523-L1532)
and [page starts](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/MachOFile.cpp#L1608-L1617)
using a synthetic [chained starts layout](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/fixup-chains.h#L48-L77).
Clang emits ADD with UXTW #2 and #1 for the 32- and 16-bit arrays,
then MUL for the [page-size product](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/MachOFile.cpp#L1630-L1633)
used to form a single-start chain address.
The test poisons the high halves of the index registers, checks that a missing
segment skips the page read, and exercises a denied access. This workload
assumes prevalidated records; it does not parse untrusted input.

The ninth [thread data probe](thread_data.c) stores a guest word via
TPIDRRO_EL0, yields, reloads the base after register poisoning, and returns
the slot value plus one. Two contexts share guest code and memory. Denying
the last byte of one store must prevent any change to either slot.

Tests check checksums, data, guest access counts, inactive-table
short-circuiting, stack restoration, missing
terminators and parity with accepting/declining test backends. They do not
load macOS or execute the objects on the host.
