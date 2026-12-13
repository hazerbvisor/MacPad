# ARM64 guest clock fallback

A **virtual** clock for MacPad’s mapped interpreter. No host time, device
mapping, system register, Mach operation, Apple binary or executable
allocation is used. The harness sets cumulative nanoseconds. Absolute ticks
exclude sleep and continuous ticks include it. These units match the 1:1
timebase in [bootsvc](../bootsvc); if both are used, supply the same
absolute count to both services.

```c
mp_clockpage_t page = {0};
if (!mp_clockpage_update(&page, absolute_ticks, sleep_ticks)) return 0;
mp_cpu_stop stop = mp_cpu_run_mapped(&cpu, budget, fetch, mp_clockpage_read,
                                     NULL, &page);
if (stop == MP_CPU_SVC && cpu.x[16] == MP_CLOCKPAGE_ABSTIME)
    return mp_clockpage_handle(&page, &cpu, stop, fetch, &page, &trap)
           == MP_DARWIN_RESUME;
```

In this example the code fetcher ignores context. For larger guests, wrap
the read callback and pass the clock inside the task context. Reserve the
guest commpage against other mappings. Route **only data reads** here,
never writes or fetches. Reject failed or crossing accesses rather than
passing them to another mapping. Serialize updates between slices, do not
advance time on reads, and dispatch each SVC once.

| Guest data at 0xfffffc000 | Width | Value |
| --- | ---: | --- |
| +0x91 | 1 | 0: no continuous hardware clock |
| +0x98 | 8 | Little-endian cumulative virtual sleep offset |
| +0x90 | 1 | 0: USER_TIMEBASE_NONE |

All other offsets and widths fail with no copy. For a verified
`svc #0x80` with W16 = −3 and zero upper bits, the handler returns **only
absolute ticks** in X0. It preserves flags, the already-advanced PC and
every other register. This intentionally accepts only the selector encoding
from the published fallback, not all XNU aliases. Other selectors, including
the direct continuous-time trap, stop unsupported. Bad stop provenance
or a malformed clock is invalid. Monotonicity is checked for both counters
and their sum must fit in 64 bits.

Run `sh clockpage/test.sh`; add `--assemble` to compare the checked-in
instruction words with Clang and llvm-objcopy. Our [probe](probe.s) reads
the offset twice across a trap, retries when the two samples differ,
then adds the stable offset in guest instructions. The test advances both
counters once and checks the retry, a low-word rollover, and the exact sum.
Negative paths include a denied store, an unavailable hardware counter
instruction and a fetch from the data address. This is a narrow fallback
test, not proof that any particular loader reaches it or that macOS boots.

## Source basis

Apple's published XNU [clock modes][modes], [ARM64 address][base] and
[slot layouts][slots] define the flags and base. The
[continuous-time wrapper][cont] selects hardware or a double-sampled
offset plus absolute time. The [absolute-time wrapper][abs] supplies
the [trap number][number], and the [ARM64 handler][return] sets X0.

[modes]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L37-L40
[base]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L153-L195
[slots]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm/cpu_capabilities.h#L311-L323
[cont]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/wrappers/mach_continuous_time.c#L58-L120
[abs]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/wrappers/mach_absolute_time.s#L233-L268
[number]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/arm/traps.h#L34-L35
[return]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm64/sleh.c#L2137-L2165
