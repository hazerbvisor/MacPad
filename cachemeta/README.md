# Split-cache provenance: inert test profile

Run `sh cachemeta/test.sh`. The tests construct their own little-endian byte
arrays in memory. No Apple cache, SDK, filesystem input, or device is required.

This is a metadata check, **not** a dyld loader or a compatibility verdict.
`mp_cachemeta_check` compares a caller-specified, nonzero main UUID, CPU magic
(arm64 or arm64e), cache type and subtype. The platform must be macOS, not
a simulator. Children are supplied in table order. Their distinct UUIDs and
first mapping offsets must match the parent's records. `mp_cachemeta_locate`
translates one nonempty, unslid address span to a file index and offset;
it cannot span mappings, even adjacent ones.

## What the fixture models

- One fixed 552-byte header profile; only the 32-byte ordinary mapping records
  and 56-byte subcache records with suffixes. No older entry layouts or
  mapping-with-slide tables. Other unused fields are not validated.
- At most eight files including the main fixture, 4 MiB per file, 16 mappings
  per file, 64 MiB region. All share one declared region. VM ranges are
  ascending, disjoint, and may have gaps. Each file starts its first mapping
  at offset zero, including the metadata, and has contiguous file ranges.
  The allowed maximum labels are R, RW and RX; labels never set host permissions.
- Inputs are immutable for each call and are not retained. Concurrent readers
  use separate reports; the returned numeric snapshots may be shared read-only
  after publication. No protection against simultaneous input writers is implied.
- The numeric file index refers to the original input order, not a path.
  Suffixes are checked for bounded form only and never used as filenames.
  UUID agreement is not cryptographic authentication. No signatures, image
  tables, rebasing, binding, pointer authentication, or boot behavior are tested.

## Layout references

The byte offsets are from Apple's open-source dyld, fixed at
`fd8d0c4d52320ebf64db34f3cb280310d905c5ae`:

- [Header and records](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h):
  mapping fields at 16/20, UUID at 88, family fields at 104 and 456,
  platform/flags at 216/220, region at 224/232, subcache table at 392/396.
- [Subcache entry layout choice](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.cpp#L159-L166)
  and [architecture magic](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L88-L93).

The size caps, zero slide-table requirement and exact region agreement are
MacPad test policies, not rules for real macOS files.
