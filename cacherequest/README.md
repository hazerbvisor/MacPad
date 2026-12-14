# From guest file handles to a private cache snapshot

```sh
sh cacherequest/test.sh
sh cacherequest/test.sh --assemble  # Clang and llvm-objcopy
sh cacherequest/test.sh --qemu      # offline ARM64 emitter replay
```

This **isolated** plain ARM64 fixture connects [virtual files](../darwinfiles/)
to the [private cache map](../cachemap/). Only the opt-in [call](../tests/bootcache/)
and [restart](../tests/bootrestart/) tests enable that bootroute service.
No test maps host pages or runs any Apple binary. The original guest
and the synthetic three-member data set are both built from source.

## What happens inside this guest

1. [The probe](probe.s) requests shared region information (294), observes
   the empty-region error and opens the virtual directory. It reads one
   16 KiB page per member, constructs both child names from the parent
   suffix records and checks both 16-byte UUIDs. It keeps the three file
   handles open and constructs the file and mapping arrays on its stack.
2. A retired [BSD 536][calls] presents two pointer/count pairs. The
   [decoder](mp_cacherequest.c) checks the full selector, bounds, natural
   alignment, non-overlap, reservation and live owner before using private
   copies of the [12-byte file records and 48-byte mapping records][wire].
   It checks each entry against the exact ordered unslid rows in the
   independently inventoried members, including both permission fields.
   A guest cannot choose a host path, address, slide or execution target.
3. The mapper still requires its separate trusted reference bytes, region,
   loader and dependency identities. It builds a private copy. Only after
   success does this dispatcher revoke empty-region responses and publish
   the map. No host mapping or native file descriptor is involved.
4. Guest code closes every descriptor before calling 294 again. The test
   clears the table and overwrites the original input buffers after close.
   The guest reads the actual slid base from its private copyout, computes
   the in-cache target and branches to the original [restart
   fragment](../cachemap/probe.s). That fragment follows its image index
   and performs one private 40 + 2 store. No host assignment supplies the
   target or result.

## Contract and limits

The caller owns one stable, serialized address space and supplies the
independent pin and already-empty, disjoint reservation. The file table is
borrowed until calls finish. Copy-in must be atomic per array and confined
to the private task. Guest read errors, missing descriptors, or allocation
failures return a modeled BSD errno. Unrecognized shapes or mismatched
bytes stop unsupported, never as an alternate host syscall. Clear the table
and close the snapshot on all teardown paths. Do not reuse translations
across mapping changes.

By default, this test admits only regular file records. The linked test
also exercises the [published request builder's][builder] extra final
descriptor {-1,1,0} and [private-memory copy-in][copy]. This form requires
an explicit, independently supplied `config_reference`. The final row has
a page-sized, read-only destination at the main header's unslid dynamic
offset. Its file-offset field is a guest virtual address, never a host
pointer. Only one aligned 16 KiB page disjoint from both arrays and the
reservation may be copied. All bytes must match the trusted reference,
including padding. No other negative descriptors or anonymous data pass.

Neither form supports slide-info records, fixups, authentication,
protection extensions or large cache files. The trial slide
is chosen by independent fixture policy; it must be zero when maxSlide is
zero and otherwise below the [exclusive syscall bound][slide]. This is not
kernel ASLR, a general dyld implementation or a macOS boot.

The test runs at slides 0 and 16 KiB. Every one of 2,976 individual wire
bit flips is rejected from a freshly retired SVC. Other controls cover
wrong tasks, closed descriptors, overlapping regions, oversized
counts, failed copies, mismatched reference, stale code and padding, and
missing, short or wrong-UUID data. The optional replay compares emitted
arithmetic with the interpreter; all I/O, memory and control flow remain
modeled. It is not live device JIT.

[calls]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L848
[wire]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/shared_region.h#L171-L202
[slide]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/vm/vm_unix.c#L2032-L2095
[builder]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L1100-L1155
[copy]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/vm/vm_unix.c#L1246-L1287
