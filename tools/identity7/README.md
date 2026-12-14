# Local evidence for one standalone loader and its complete cache set

This separate, opt-in check **reads every byte** of the selected files for
SHA-256. Do not run it as a routine CI inventory. It never maps an image,
executes guest code, returns an instruction, opens a network connection or
writes image data. It only prints identifiers, lengths, offsets, metadata
and hashes. No permissions or system settings are changed. It is **not**
a signature checker, authenticated source, approval to run software, or the
trusted issuer required by [entryproof](../../entryproof/README.md).

## Establish the reference before comparing

1. A trusted owner must independently identify a known-good installation
   they are authorized to inspect. Verify its [build number][build] and
   integrity through a trusted process independent of the files under
   evaluation. Apple's [signed system volume][ssv] protects system content;
   this script cannot attest the boot chain or establish the provenance of
   every cache member. An [Apple code requirement][codesign] can be a
   separate source check where applicable, not a substitute for exact build
   and cache identities. If the source cannot be verified, stop.
2. On that source, obtain the explicit regular file paths locally. Use the
   [metadata-only inventory](../cache-inventory.md) for child count, UUIDs
   and table order. No automatic discovery, extraction or suffix expansion.
   Use the actual build and every declared child in table order, excluding
   separate symbols. Example paths and build are illustrative:

   ```sh
   sh tools/identity7/check.sh --observe --build 25G342 \
     --loader /usr/lib/dyld --main /explicit/main \
     --member /explicit/child1 --member /explicit/child2
   ```

3. Preserve the reviewed `evidence_sha256` through an independent, trusted
   channel outside the candidate inputs. Compare locally on the candidate
   with `--expect <64 lowercase hex digits>` **instead of** `--observe`.
   Only the fingerprint need travel; do not upload or commit Apple files.
   Passing a digest just observed from the candidate proves nothing about
   its origin. The build is a caller-supplied label, never an attestation.

A match means identical recorded evidence, not admission. All successful
reports retain `status: not-admitted`. Mismatch, read error or unsupported
profile returns 1 with no partial report. Usage errors return 2. Keep local
metadata private as appropriate.

## Retain the compared loader without reopening it

For a trusted local caller only, `check.checked_snapshot(helper, *,
expected, build, loader, main, members)` takes a trusted build of
`profile.c`, the independent lowercase hex fingerprint, build label and
explicit paths (children as a list or tuple). The command line has no
snapshot mode. Do not take the helper from a candidate or guest.

The immutable `wrapper` bytes include any FAT container. The API retains
the same blocks it hashes, then checks the final whole-object and selected
slice hashes again. The result also carries canonical `evidence_json` bytes,
the raw 32-byte `evidence_sha256`, and the main cache's unslid `cache_base`,
`cache_size` and `cache_max_slide` read from the first **hashed** cache block
and cross-checked against the inventory. The v1 fingerprint is unchanged.
Failure raises; never fall back to opening the paths again. Keep the object
in process and do not serialize it. No cache payload is retained; later
cache use requires separate verification of the exact bytes to be used.

This is **data, not an issuer**. A trusted consumer must check authorization
separately, rederive the layout and entry from this exact wrapper, and not
accept a constructed object or a caller-supplied digest as proof of origin.
A match does not establish Apple provenance. For example, [Apple's published
cache builder][adhoc] marks the code directory ad hoc and supplies an empty
CMS blob. This is separate from [signed-volume protection][ssv] in a verified
boot chain. Neither the cache UUID nor a signature check of the standalone
loader attests the source of the entire split cache.

## Scope and next gate

The [C profile](../../bootloader/README.md) must identify a single ARM64
candidate of the seven-segment, five-start ARM64e USERLAND24 shape. It
validates a four-byte RX entry span, not the entry contents. The wrapper
hashes both the complete standalone file and exactly the selected slice;
the FAT offset is **not** added to the reported slice-relative entry.
The cache inventory checks ordered identities and VM offsets, including
the embedded loader UUID. Its raw subtype must also match the standalone
slice. Main and child cache UUIDs must differ from the loader UUID. Each
member has a separate whole-file digest. `evidence_sha256` hashes the
`evidence` object alone as sorted compact ASCII JSON without a newline.

C11 and Python 3.9+ are required. Limit: 64 MiB standalone file, 32 GiB
aggregate, 128 cache files, 256 KiB hash reads. Final symlinks and duplicate
files fail. Metadata and hashing share a file descriptor per input. Stat
checks across the set catch common changes, **not** an atomic snapshot.
Use stable, trusted inputs. A consumer must authenticate the exact immutable
bytes it uses, not reopen these paths on the strength of a match.

The separate [ARM64e entry proof](../../entryproof/README.md) rederives the
entry from the immutable wrapper and validates guest placement before
interpreting one unchanged instruction. The test connects these components
only for original fixtures. No production authority is configured and no
Apple loader instruction has run. Even a genuine one-word result would not
establish dyld self-rebase, dependency resolution, launchd or a desktop.

`sh tools/identity7/check.sh --test` uses only original inert metadata,
including a FAT slice crossing a hash block boundary and payload changes
that leave all inventory UUIDs intact.

[adhoc]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/cache_builder/SubCache.cpp#L584-L623
[build]: https://support.apple.com/en-us/109033
[ssv]: https://support.apple.com/guide/security/signed-system-volume-security-secd698747c9/web
[codesign]: https://developer.apple.com/library/archive/documentation/Security/Conceptual/CodeSigningGuide/Procedures/Procedures.html
