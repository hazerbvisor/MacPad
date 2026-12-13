# Guest task initialization after self-rebase

`sh guestinit/test.sh` (also part of `make test-rebase-chain`) runs an
original LLVM-linked ARM64 guest from its own entry PC. No Apple binary or
SDK is required. This variant connects a subset of [mach_init()][init] to
the earlier [rebase and protection path](../guestprotect/). It is **not**
a completed mach_init, a functional Mach kernel, or proof of macOS boot.

The published [dyld startup sequence][sequence] calls [mach_init][call]
between a standalone loader's rebases and its later read-only request.
This guest issues the following [sign-extended X16 traps][stub] in that
order, storing their returned local names in writable guest data:

| [Selector][numbers] | Local effect |
| --- | --- |
| −28 task_self_trap | A virtual kernel-owned task endpoint with a [send grant][rights] for the current guest only. |
| −26 mach_reply_port | A fresh [receive endpoint][rights] owned by the guest. No implicit send grant. |

The host reserves two distinct task-local names before execution. Only
the host can access the bus IDs. No host port or process exists behind
them. Callers must serialize the bus and task, never recycle task IDs, and
call `mp_guestinit_close` before task cleanup, including partial startup.
Each operation stages a copy of the bounded pointer-free bus. Allocation
failure returns a zero name in X0 without leaking a port; other registers
and the advanced PC are preserved. Only the two initial calls are modeled.
Stop on unsupported requests, including aliases, replays or the wrong
order. This is not a Mach rights database, kernel request server or MIG.

The guest then reads the kernel and 64-bit user page shifts. Both are
**one-byte data reads** at [layout v1][layout] [RO base][base]
`0xfffff4000` plus [0x37 and 0x25][slots] respectively, not offsets in
the clock page. Reserve that guest page independently; never forward
reads to host memory. This profile only models matching shifts of 12 or
14. The probe requires 14 and rejects a 4 KiB guest before protection.

Both original layouts reach the read-only request, verify successful
reads through the relocated pointers and fault at the intended rewrite.
Controls exercise wrong task, selector aliases, trap order, exhausted bus,
local send/receive isolation, read boundaries and cleanup without dropping
unrelated traffic. CPU capability setup, pthread initialization, stack
guard setup, process configuration and cache handoff are not implemented
by this probe.

[sequence]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1370-L1441
[call]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1317-L1321
[init]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/mach/mach_init.c#L132-L170
[stub]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/arm/syscall_sw.h#L106-L117
[numbers]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/syscall_sw.h#L103-L106
[rights]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/kern/ipc_tt.c#L1260-L1334
[base]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L163-L166
[layout]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L266-L277
[slots]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L310-L330
