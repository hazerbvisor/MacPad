# Inert cache image lookup

Run `sh cachelookup/test.sh`. This checks whether an exact install name in
MacPad's **own** cache index points to the claimed embedded dylib. It does not
search the host or load anything. The tests construct all bytes in memory.

`mp_cachelookup_find` takes an immutable main-then-children set, its expected
[cache identity](../cachemeta/README.md), and a byte-counted name excluding
the final NUL. On success it returns the image table index, member index,
member-relative file offset, **unslid** Mach header address and embedded
image UUID. The result owns no pointers. Errors, including a missing name,
clear the result. A match is not published until every record passes.

## Two address spaces

- The main header's modern `imagesOffset` and `imagesCount` are at 448 and
  452. Each 32-byte [image record](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/dyld_cache_format.h#L149-L156)
  holds an unslid VM address at +0 and a path offset at +24. The [index and
  names](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.cpp#L291-L361)
  come from the main file's first read-only mapping, after the header,
  mapping table and subcache records. Each path must end in that mapping.
- The image address resolves through the **owning mapping**, which can be
  in another member across a VM gap. Its file offset is the mapping's file
  offset plus the address delta, not a delta from the main cache base.
  The complete declared image extent must fit a separate RX-labelled mapping.
  The fixture has no executable payload. An optional in-cache loader reserves
  its own RX mapping; use `mp_cachemeta_check_dyld` separately to check it.

## Narrow test profile

At most 32 rows, with distinct, non-overlapping image spans and path strings.
Names are absolute printable ASCII labels (2–255 bytes, no spaces, backslashes,
empty components, `.` or `..`). Matching is case-sensitive. The little-endian
thin ARM64 `MH_DYLIB` has raw subtype zero, only the `MH_DYLIB_IN_CACHE` flag,
then a sectionless RX `__TEXT`, a unique nonzero `LC_UUID`, and an
[LC_ID_DYLIB](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L620-L647)
whose name exactly matches the row. These restrictions are fixture policy,
not macOS format requirements. UUIDs are labels, not authentication.

This bounded table scan does **not** implement Apple's modern path trie,
aliases, old image tables, version selection, symbol lookup, mapping, slide,
fixups, execution, or compatibility with real caches.
