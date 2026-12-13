# Local early-startup services

[Apple's dyld source](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1358-L1377)
places a trace marker before rebasing. This module tests a guest boundary
for that **kind** of marker and an independent virtual clock. It does not
establish which calls a particular build will issue before relocation.
It neither loads dyld nor performs relocation.

Use one initialized `mp_bootsvc_t` per task. The harness supplies an absolute
nanosecond count with `mp_bootsvc_set_time`. Equal values are allowed, a
decrease is rejected, and no read advances the clock. After a real
`MP_CPU_SVC` stop, route a supported selector once:

```c
mp_darwin_result r = mp_bootsvc_handle(&svc, &cpu, stop, fetch, write,
                                       context, &trap);
```

It reuses [the checked decoder](../darwinabi/mp_darwin.h). Choose the
handler before dispatch; do not fall through to another ABI. The fetch
mapping must remain stable and writes must publish the entire span or
nothing. Guest addresses are never cast to host pointers.

| X16 | Fixture request | Effect |
| --- | --- | --- |
| 179 or 180 | X0 is a 32-bit DBG_DYLD ID | Retain only ID and virtual tick. Discard arguments without dereferencing them. Keep the first 16 events, then increment a saturating drop count. |
| 294 | Normal shared-region query, explicitly empty reservation only | Return guest ENOMEM (12), X1=0 and carry set. No guest copyout. |
| 116 | X0 and X1 zero, X2 nonzero | Copy just the requested absolute time to X2 as one little-endian u64. A failed write returns guest EFAULT (14) and sets carry. No calendar or timezone support. |
| Sign-extended −89 | X0 is the guest timebase output | Write LE32 numerator 1 and denominator 1. Return X0=0 without changing X1 or flags. Stop unsupported on failed copy rather than reporting success. |

BSD successes zero X0 and X1 and clear carry. Unknown calls, selector
aliases, other trace classes, string tracing and unsupported clock forms
return `MP_DARWIN_UNSUPPORTED` with only the trap record changed. Invalid
stop provenance or state changes nothing. There is no host syscall,
hardware-counter emulation, commpage, wall clock, signal, or live trace.
The clock value and log policy are MacPad fixtures, not host measurements.
No dedicated trap for `mach_absolute_time()` is assumed.

Run `sh bootsvc/test.sh` or `sh bootsvc/test.sh --assemble` with Clang and
llvm-objcopy. The [original guest](probe.s) emits one illustrative numeric
marker, checks both timebase words, reads absolute time twice across a
low-word rollover, and computes 42 in guest instructions. The host advances
the virtual clock by 42 between reads. Separate tests cover malformed stops,
selector aliases, saturating logs, time rollback, split and read-only
destinations, wrapping addresses and a final byte at UINT64_MAX.

## When does startup need cache bytes?

For the published non-simulator ARM64 standalone [entry][entry], the first
operations set up registers, then [time, trace and self-rebase][start] precede
the existing-cache check. [MacPad's numeric reservation](../bootplan/README.md)
requires an independently pinned cache UUID and range, but neither provides
nor reads mapped cache bytes. A reserved range is **not** a loaded cache.

The task owner may call `mp_bootsvc_set_empty_region(&svc, 1)` only while its
virtual shared region is reserved and empty. Revoke with 0 before changing
that state. Unknown (the default) and mapped regions are unsupported. The
[normal query][query] must not return success with a fabricated address:
dyld would then inspect the cache at that address. On [empty][region], the
kernel returns [ENOMEM][error] **before** copyout, even for a read-only
destination. This module models the [ARM64 error registers][return] only.
It rejects null (unmap) and all-ones (end map-with-linking) requests. A
second guest probe branches on carry and the error value, then reads back
its intact output canary.

For the [ordinary first-process path][load], after another unsuccessful
reuse check, dyld [opens the main cache and members][split] and needs a
[16 KiB first-page read][first] for each. Missing guest files, unsupported
services and unauthenticated mappings must not become host fallbacks.
Returning an empty-region error does not implement those reads, imply all
configurations require a cache, or prove a particular dyld reached this code.

[entry]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L85-L90
[start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1358-L1400
[query]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/DyldDelegates.cpp#L341-L359
[region]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/vm/vm_unix.c#L968-L1097
[error]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/errno.h#L102
[return]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/dev/arm/systemcalls.c#L496-L514
[load]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L1251-L1274
[split]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L1060-L1083
[first]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L170-L192

## ABI references

- XNU [BSD numbers and signatures][calls], [trace class][kdebug] and
  [absolute-time output][clock].
- XNU [timebase selector][selector], [pair layout][fields] and
  [timebase implementation][timebase]. The checked write failure policy
  here is intentionally stricter than that implementation.

[calls]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L185-L445
[kdebug]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/kdebug.h#L54-L104
[clock]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_time.c#L113-L153
[selector]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/syscall_sw.h#L160
[fields]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/mach_time.h#L33-L39
[timebase]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/kern/clock.c#L376-L391
