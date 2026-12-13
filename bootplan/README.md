# Bootstrap range policy

Run `sh bootplan/test.sh`. This module checks numeric metadata for a
**standalone**, plain ARM64 macOS `MH_DYLINKER`. It does not admit a cache
member or implement a loader. The test invents all identities and ranges.

## Contract

- A separate, trusted manifest supplies the loader UUID, SHA-256 digest of
  one thin slice, byte length, unslid base, page size, maximum slide and an
  already placed guest reservation for a cache with a **different** UUID.
  A caller must extract the observed metadata and compute the digest over
  the same immutable bytes. Copying expectations from that input tests
  consistency only. This code does not compute digests, verify signatures,
  select a slice, authorize guest software or validate the cache itself.
- The caller must reject unknown commands, segments, sections and unsupported
  pointer formats before normalization. Supply guest VAs **before** slide,
  slice-relative file offsets, complete header-plus-command extent, one
  file-backed code section, a thread entry and one chained-fixups span.
  The supported arm64 subtype is exactly zero. Admit only `MH_NOUNDEFS`
  with optional `MH_DYLDLINK` and `MH_PIE`. No ARM64e or authenticated fixups.
- Use 4–16 segments, at most 64 MiB each for slice length and total mapped
  size. The first is RX text, the last R linkedit, with RW/NX data between;
  maximum and initial protections must agree. At least one regular and one
  explicitly flagged data range are required. Preserve the actual
  [SG_READ_ONLY flag](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L381)
  on a data range. Never infer it from a name. VM and file starts are aligned
  to the chosen 4 or 16 KiB page. Only the last R mapping can have a short
  non-page-multiple extent, and then it is exactly file-backed.
- File spans cannot overlap. Slid VM ranges must be disjoint, cannot wrap
  even at the maximum slide and must avoid the reserved cache interval at
  the selected slide. The caller still has to check collisions with the
  app, stack and all other reservations. Each different slide needs a fresh
  validation. Header bytes, padding, data and linkedit are not fetchable.

## Why fetch and lockdown are separate

Apple's standalone dyld [rebases itself](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1166-L1196)
before [configuration and lockdown](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1324-L1332).
The [in-cache path](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1266-L1274)
is different. This policy keeps those paths separate:

1. `mp_bootplan_check` validates the inputs and publishes a numeric snapshot,
   or clears the output. The owner must serialize access. No pointers to
   bytes are retained. Do not directly edit, rewind or reuse a live plan.
2. `mp_bootplan_can_fetch` accepts one aligned instruction in the code
   section. `mp_bootplan_can_store` checks a nonempty span in one currently
   writable range, including zero-fill. `mp_bootplan_slot` additionally
   requires an aligned, file-backed eight-byte slot and returns its original
   file offset. That does **not** establish membership in a fixup chain.
3. `mp_bootplan_lock` models an exact whole-range guest request on explicitly
   flagged data, reducing both guest access and its ceiling to R. It never
   changes a host permission. No call restores W. Separate regular data
   remains writable.

The plan neither performs reads or writes nor handles a guest protection
syscall. Its checks must be enforced by the owner before actual operations.
Passing this test does not establish live self-rebasing, dyld or macOS boot.
