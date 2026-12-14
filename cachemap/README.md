# Mapping an original split-cache fixture

This is a **virtual, plain ARM64** test, not a macOS boot or an Apple cache
loader. All member bytes, names and guest instructions come from this
directory. The [test-only builder](test_fixture.h) generates independent
reference and input buffers for this test and other guest-service checks.
No host cache file, executable allocation, device privilege or Apple binary
is involved.

```sh
sh cachemap/test.sh                 # C11 host test, also in make test
sh cachemap/test.sh --assemble      # verify probe.s with Clang and llvm-objcopy
sh cachemap/test.sh --qemu          # offline translated replay; ARM64 Linux tools
```

Set `CLANG` / `OBJCOPY` or `AARCH64_CC` / `QEMU` to override those tools.
The replay uses the [existing emitter](../jitreplay/) to translate only
arithmetic blocks, links them ahead of time, and requires an exact hit for
each block on the second task. Memory, branches and traps stay interpreted.
This does **not** test live JIT or an iPad.

## What the guest does

The [bootstrap fragment](probe.s) starts with a private stack and no cache
address in its registers. After a real guest `svc #0x80`, the harness
dispatches X16 = 294 to `mp_cachemap_query` for an **already mapped**
region. The guest reads the returned base, subtracts the header's unslid
base, adds that slide to the header's in-cache entry and branches there.
No host continuation sets the restart PC. The second fragment follows the
main image index across a gap into the library member, checks the fixture
image type and an identifier byte, and updates the loader member's private
data from 40 to 42. The host checks the full identity before admission.

| Guest pages (16 KiB) | Owner | Access |
| --- | --- | --- |
| 0 | Main header, index, names and child table | R |
| 2, 3 | Child header and trie, then library metadata | R, RX label but no fetch |
| 5, 7, 8, 9 | Child header, loader, private data and read-only tail | R, RX, RW, R |
| 1, 4 | Reserved holes | None |
| 6 | Hole by default, optional fixed-size configuration page | None or R |

The two tasks use the same virtual addresses but different storage. Each
must produce its own 42 after the input buffers are overwritten and even
after the other task closes. Tests cover zero and two nonzero slides,
all file truncations, bad pins and identities, corrupt lookup metadata,
unaligned and cross-mapping accesses, fetch from headers and padding,
read-only stores, malformed service stops, selector aliases and bad copyout.

## Ownership and limits

- Reserve the entire slid guest interval, including holes, apart from any
  other task-local ranges before calling `mp_cachemap_open`. The caller
  owns address-space composition and must not route denied accesses inside
  that reservation to another mapping.
- Pass a null handle and independent trusted fixture reference bytes for
  **every** member. Never derive the reference or the pins from the input
  being checked. Exact comparison is practical only for these small fixtures;
  the API cannot establish the origin of caller-supplied references. UUIDs
  are labels, not cryptographic authentication.
- [Member and loader checks](../cachemeta/) and [exact lookup](../cachelookup/)
  must also succeed. The initial guest permissions govern each full transfer;
  no later promotion or W+X is allowed. Even within an RX mapping, only one
  aligned 4-byte word of the checked loader's `__text` can be fetched.
  Unslid pointers stored in guest headers are not edited.
- The map privately snapshots at most 8 × 4 MiB of backed files plus, only
  with `mp_cachemap_open_configured`, one 16 KiB configuration page.
  This page must match a separate, full-length expected buffer. The unslid
  destination must match the pinned [header's dynamic-data fields](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h#L108-L109),
  fit entirely in a page-aligned gap and stay read-only. A declaration
  without the page, the reverse, or an overlap with a file is rejected.
  Neither fetch nor write can ever use this data as a fallback.
- Each
  successful open has one serialized owner; invalidate translations before
  close or replacement. No pointers into the snapshots escape. A declined
  operation never publishes partial bytes.
- Use `mp_cachemap_query` **instead of**, not after, the [empty-region
  handler](../bootsvc/) for this one mapped selector. It rechecks the
  retired instruction and copies out one little-endian guest address through
  a checked private destination outside the reservation. On failure the
  guest gets EFAULT and carry; null/unmap, all-ones and aliases stop as
  unsupported. No unmap or host fallback exists. The optional [536
  dispatcher](../cacherequest/) is separate from this query.
  See XNU's [query](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/vm/vm_unix.c#L968-L1036)
  and [ARM64 return path](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/dev/arm/systemcalls.c#L457-L501).

This isolated test does not alter the existing empty-region boot route.
It does not resolve exports, apply slide-info fixups, authenticate ARM64e
pointers, prove a real dyld restart or admit a macOS image.
