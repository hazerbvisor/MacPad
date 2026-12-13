# Local split-cache inventory

For a macOS installation you are authorized to inspect, use Python 3.9+.
Supply paths to regular files explicitly. No search, suffix expansion or
privilege changes are needed. The example paths, build and UUIDs are illustrative.

```sh
python3 -I -B tools/macpad_cache_inventory.py --build 25G83 \
  --main /explicit/cache --list-only
```

This reads **only the main file**. `declared_children` lists the expected
UUIDs and offsets in table order, not filenames. To check the set, repeat
`--member` for each child in that order, excluding the separate symbols file.
Omit `--list-only` even for a cache without children. The two optional UUID
checks refer to **different** things: the main file and the embedded
`MH_DYLINKER`. Supply the latter from the corresponding standalone
[loader inventory](README.md), not from a cache file.

```sh
python3 -I -B tools/macpad_cache_inventory.py --build 25G83 \
  --main /explicit/cache --member /explicit/child1 --member /explicit/child2 \
  --main-uuid 00000000-0000-0000-0000-000000000001 \
  --loader-uuid 00000000-0000-0000-0000-000000000004
```

The output is always `not-admitted`. For a full set, `members[0]` is the
main file, followed by the declared children. `dyld.member` indexes that
array. `dyld.header_file_offset` and `dyld.entry_file_offset` are relative
to **that member**, not the main file or the shared region. Addresses in
the main header are unslid. `dyld` is null in list-only mode and for caches
that declare neither address. Requiring a loader UUID fails in the latter
case. Neither a match nor an absent loader predicts whether macOS will boot.

- Checks macOS ARM64-family labels; up to 128 files, 32 mappings each,
  header extents 400–1024 bytes. Requires ordinary mappings and corresponding
  per-mapping slide records to agree. Checks file and VM spans, first mapping
  against each member's own declared base, and non-overlap across members.
  Allows VM gaps. Reports the version word only for nonempty slide ranges
  inside final read-only linkedit. `auth_data` is a mapping flag, not an
  inspection of pointer contents. No slide or fixup is applied.
- Uses 24-byte records through header extent 456 and 56-byte records after
  that. Ignores suffixes. Does **not** require children to repeat the main
  cache's region size or subtype: the builder sets each child's own base
  and initially zero size; universal children can be shared between flavors.
- When present, requires the loader header, commands and four-byte entry span
  in the same RX-labeled mapping; checks the adjusted `LC_UNIXTHREAD` PC
  when present. Does not verify section membership, instructions, code
  signatures, hashes, cache paths, slide contents or authenticity. Unsupported
  layouts can fail even for valid files. Build is a caller label.
- Uses the [preflight reader](macpad_preflight.py): maximum 32 bytes per
  read, 64 KiB per file, final symlinks rejected. Files inspected sequentially
  are not a single atomic snapshot; use stable inputs. Outputs no file paths
  or file strings. Exit 1 on inspection failure without a partial report;
  2 on invalid arguments. No cache payload copy, execution, or host mapping.

`sh tools/test.sh` runs the isolated command on original inert metadata only.

## Format sources

Apple dyld, revision `fd8d0c4d52320ebf64db34f3cb280310d905c5ae`:

- [Mapping and slide layouts](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h#L32-L150),
  [record width](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.cpp#L159-L166)
  and [linkedit slide ranges](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L330-L389).
- [Cache flavors](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L1320-L1344)
  and [builder mapping, base and member fields](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L1445-L1645).
- [Adjusted entry PC](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/NewSharedCacheBuilder.cpp#L8841-L8852)
  and [loader-to-loader UUID comparison](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1206-L1253).
