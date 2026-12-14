# Read-only virtual Darwin descriptors

```sh
sh darwinfiles/test.sh
# Optional: reassemble our own ARM64 probe and compare every byte
sh darwinfiles/test.sh --assemble
```

This covers one step **after** an [empty shared region](../bootsvc/),
not a mapped cache. In the published dyld sources, a cache directory is
[opened read-only][dir], the main and split members are [opened relative
to that descriptor][openat], and a [16 KiB first page][pread] is required.
This does not establish which calls any installed build actually makes.

One serialized task gets a fresh table and immutable [guestfs](../guestfs/)
registrations for one directory and up to 15 direct children. The owner
supplies all names and content. No host path lookup, descriptor, native
syscall or guest-provided task ID exists. Clear the table on **every**
teardown, including an interrupted guest. Do not reuse it across tasks.

* Guest BSD open (5/398) uses an absolute NUL-terminated path; openat
  (463/464) requires a live directory descriptor and a single relative
  component. Only flags and mode zero. No traversal, aliases, writes,
  symlinks, current working directory or descriptor inheritance.
* Pread (153/414) stages up to 16 KiB using the existing bounded 4 KiB
  reads and issues **one** all-or-nothing copyout of actual bytes.
  A short file returns a short count; EOF or past returns zero. The guest
  must check the count. File limits remain 4 MiB, not real cache sizes.
* Close (6/399) invalidates the descriptor. Descriptors start at 3 and
  are never recycled in a session. The alternate selectors are the
  noncancelable forms; no cancellation model is provided.
* Pass a genuine retired SVC to exactly one handler. Full X16 selects the
  operation. Unsupported selectors, flags or counts stop unsupported.
  Results use guest X0 / X1 and carry with [guest errno values][errno].
  This is a deliberately narrow ABI, not a POSIX filesystem.

The [original probe](probe.s) sees the reserved-region miss, opens the
directory and primary member, reads one full page, constructs a second
name from the first page's suffix, reads the second page and compares its
full UUID to the parent record. The harness independently inventories the
actual copies with [cachemeta](../cachemeta/). Two suffixes pass; a missing,
short, inaccessible, mismatched or malformed case cannot report success.
Other controls cover SVC provenance, bad paths and descriptors, exhausted
tables, wraparound, short reads and copyout. This standalone test does
not authorize code, start launchd, or prove that macOS boots.

[dir]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/DyldProcessConfig.cpp#L1180-L1199
[openat]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L488-L541
[pread]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L170-L174
[errno]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/errno.h

References: XNU [syscall definitions](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master),
[read-only flags](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/fcntl.h#L94)
and [ARM64 returns](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/dev/arm/systemcalls.c#L496-L514).
