# Split-cache provenance: inert test profile

Run `sh cachemeta/test.sh`. The tests construct their own little-endian byte
arrays in memory. No Apple cache, SDK, filesystem input, or device is required.

This is a metadata check, **not** a dyld loader or a compatibility verdict.
`mp_cachemeta_check` compares a caller-specified, nonzero main UUID, CPU magic
(arm64 or arm64e), cache type and subtype. The platform must be macOS, not
a simulator. Children are supplied in table order. Their distinct UUIDs and
first mapping offsets must match the parent's records. `mp_cachemeta_locate`
translates one nonempty, unslid address span to a file index and offset;
it cannot span mappings, even adjacent ones. The report also retains the
declared region size, including any unmapped holes.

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

## Optional in-cache loader handoff

`mp_cachemeta_check_dyld` checks a **later** handoff, not the app's initial
entry. It rechecks the immutable file set and accepts a separate bootstrap
image UUID, unslid region base and requested byte slide. It returns the
owning member index, two member-relative file offsets, the slid header and
entry addresses, and the bounded slid `__text` span. File offsets never include
the slide. No address is a host pointer or permission to run code. A failure
clears the report; a cache
without either address reports `MP_CACHEMETA_NO_DYLD` for a valid slide.

Apple's [cache header](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h#L42-L68)
defines the unslid `dyldInCacheMH` and `dyldInCacheEntry` at offsets 120
and 128, plus `maxSlide` at 240. The published [restart path](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1114-L1158)
compares the embedded loader's UUID against the bootstrap loader's UUID,
not the main cache UUID, and applies the cache slide to both addresses.

MacPad narrows this check to a deliberately inert fixture:

- A 4096-byte aligned region base, image header, slide and maximum slide.
  The maximum is at most 64 MiB; even the largest slide must leave the
  entire region representable without wrap.
- A thin ARM64 `MH_DYLINKER` header, raw CPU subtype and flags zero, with
  exactly three commands: [LC_UUID](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L1097-L1101),
  [LC_ID_DYLINKER](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L731-L745)
  (the inert label `/usr/lib/dyld`) and one [64-bit segment](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L353-L445).
- The entire file-backed `__TEXT` must fit one initially RX mapping after
  member metadata. The entry must be a complete aligned four-byte span inside
  its sole `__text` section, not a header, a hole or executable padding.
  Segment and section offsets are relative to that member in this fixture.

The metadata tests use zero bytes for the section body and never interpret
them. The separate [guest mapper](../cachemap/) adds independent fixture
reference checks before interpreting its own original probe. This
does not validate real cache layouts, boot a system or implement dyld restart.
