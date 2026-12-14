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
Use stable, trusted inputs. A future verifier must authenticate the exact
immutable bytes it uses, not reopen these paths on the strength of a match.

For the first instruction only, a separate checked ARM64e route would need
to rederive the entry on that snapshot, validate guest mappings and stack,
and issue only the unchanged entry word at a nonzero guest slide. Require
one fetch, the expected SP-to-X0 state transition, no accesses or services,
then stop. Do not weaken the current plain-ARM64 planner or replace the
observed word with a known opcode. Even success would not establish dyld
self-rebase, system dependency resolution, launchd or a desktop.

`sh tools/identity7/check.sh --test` uses only original inert metadata,
including a FAT slice crossing a hash block boundary and payload changes
that leave all inventory UUIDs intact.

[build]: https://support.apple.com/en-us/109033
[ssv]: https://support.apple.com/guide/security/signed-system-volume-security-secd698747c9/web
[codesign]: https://developer.apple.com/library/archive/documentation/Security/Conceptual/CodeSigningGuide/Procedures/Procedures.html
