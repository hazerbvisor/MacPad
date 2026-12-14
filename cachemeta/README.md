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

## Separate arm64e v5 metadata reader

`mp_cache_v5_inspect` addresses a specific incompatibility: the inert API
above rejects nonempty parallel mapping tables and requires each child to
repeat the main region. The modern split builder emits **both** 32-byte
ordinary and 56-byte mapping-with-slide records, and puts a child's own VM
start with zero size and maximum slide in that child's header. The main
file records the bounds and each member's UUID and VM offset.
[Builder and child types](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L1320-L1462),
[table offsets and regions](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L1490-L1646).

The separate reader takes an immutable, main-first set of caller-supplied
sizes and a bounded read callback (1–32 bytes). It checks the two arrays
agree, file continuity, member identity labels, declared signature extents,
and disjoint VM spans and slide tables. It accepts the 552-byte macOS
arm64e universal profile, including development mains with production
shared members and matching-flavor stubs. At least one writable-maximum
mapping with v5 information is required. A slide table must fit the same
member's final read-only mapping. The v5 count and value-add must match
the data row and the main base respectively. Each 16 KiB page start is
either 0xffff or an eight-byte-aligned **byte** offset to a full slot.
The tables themselves may be packed without eight-byte alignment.
[Runtime bounds](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L218-L271),
[slide location](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L330-L389),
[v5 format](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h#L533-L549),
[page starts](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L2157-L2189),
[chunk alignment](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/Chunk.cpp#L181-L184),
[table length](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/NewSharedCacheBuilder.cpp#L4785-L4810).

MacPad limits this profile to 2–128 files, 32 rows per member, 1,024 rows
overall, 32 GiB each for total declared file bytes and the VM region, and
thus at most 4 MiB of page starts. `mp_cache_v5_locate` resolves one
nonempty slid span to a member index and 64-bit file offset without
reading its bytes; a gap or crossing a mapping boundary fails.

`sh cachemeta/test.sh` also exercises this profile on original sparse
metadata, including offsets above 4 GiB and every possible 16-bit start.
No suffix, payload page, fixup chain or signature contents are needed.
This is **not** cryptographic verification, rebasing, pointer signing,
guest admission or permission to map or execute. It neither changes
the older tests' admission policy nor establishes boot compatibility.
