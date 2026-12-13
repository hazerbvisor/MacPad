# Local early-startup services

[Apple's dyld source](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1257-L1264)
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

## ABI references

- XNU [BSD numbers and signatures][calls], [trace class][kdebug] and
  [absolute-time output][clock].
- XNU [timebase selector][selector], [pair layout][fields] and
  [timebase implementation][timebase]. The checked write failure policy
  here is intentionally stricter than that implementation.

[calls]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L185-L268
[kdebug]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/kdebug.h#L54-L104
[clock]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_time.c#L113-L153
[selector]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/syscall_sw.h#L160
[fields]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/mach_time.h#L33-L39
[timebase]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/kern/clock.c#L376-L391
