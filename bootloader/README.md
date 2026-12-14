# Standalone loader inspection

The iPad Files inspector and this host CLI use the same C reader. Run
`sh bootloader/test.sh` for original, inert metadata tests. For an **explicit,
authorized regular file** on the source Mac, from the repository root:

```sh
cc -std=c11 bootloader/mp_bootloader.c bootloader/mp_bootloader_fd.c bootloader/inspect.c -o inspect-loader
./inspect-loader /usr/lib/dyld
```

`sh bootloader/host.sh` runs the same inventory on an ARM64 macOS test host.
Only use that script where logging the OS build and public loader metadata is
appropriate. It probes that single path, never searches or follows a final
symlink, and prints an explicit skip if the required file is unavailable.
No Apple image, raw instruction, pointer slot, arbitrary file string or host
user path is printed or saved. Never change system settings to obtain a file.

**Status is always not-admitted.** Success identifies readable metadata;
failure clears the entire report. This is not a signer check, file hash,
immutable snapshot, or validation of every command, section, page or fixup.
Do not feed this report directly to an execution path. An independent
identity and complete mapping/ABI validation are [still required][gate].
The [Python preflight][python] reports blockers for the *original* fixture
mapper. This reader instead compares selected fields to the four-segment
bootstrap envelope and records modern chained formats without accepting them.

- Reads at most 65,536 bytes total, in chunks of at most 32 bytes. Only
  load-command metadata, the thread PC, FAT records and declared chained
  starts headers and page offsets in read-only linkedit are requested.
  Extra command IDs, section flags and declared page offsets are capped at
  16 each per image, segment and segment respectively. Numeric segment roles
  are 0 unrecognized, 1 TEXT, 2 DATA_CONST, 3 DATA, 4 AUTH_CONST, 5 AUTH,
  6 DATA_DIRTY, 7 TPRO_CONST, 8 LINKEDIT. No mappings or writes.
  A borrowed fd is read with pread, and size and times are compared again.
- Supports thin ARM64 or FAT32/FAT64 in either byte order, up to 32 records
  and 8 declared ARM64 slices. All FAT spans must be disjoint and bounded.
  Raw subtype capability bits are retained; low subtype mismatch fails the
  whole inventory. At most 4,096 commands in 1 MiB, 16 segments, 256 sections
  per segment, 8 thread states. Segment file/VM spans must be disjoint.
- The raw PC is reported separately from its offset. Only an aligned
  LC_UNIXTHREAD ARM_THREAD_STATE64 PC in a regular, file-backed RX
  `__TEXT,__text` section with matching VM and file displacement gets
  `entry_in_text`. Other layouts need separate review. The offset is in the
  selected slice, not the entire file and not a host address.
- Blockers are ORed: 0x001 FAT wrapper; 0x002 arm64e; 0x004 other subtype or
  capability mismatch; 0x008 layout; 0x010 additional commands; 0x020 missing
  or unsupported chained format; 0x040 missing UUID or unexpected loader ID;
  0x080 ambiguous or missing macOS platform/version; 0x100 entry mismatch;
  0x200 not MH_DYLINKER; 0x400 non-fixture flags; 0x800 **always unpinned**.
  A chain format denotes the type of encoded slots, not proof of a particular
  authenticated pointer. No unsupported value is reinterpreted as plain ARM64.

References: [Mach-O commands][macho], [FAT records][fat], [ARM64 thread state][thread],
[dyld chained starts][chains].

[gate]: ../docs/guest-loader-checklist.md
[python]: ../tools/README.md
[macho]: https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h
[fat]: https://github.com/llvm/llvm-project/blob/main/llvm/include/llvm/BinaryFormat/MachO.h
[thread]: https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/arm/_structs.h
[chains]: https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h

## Format-12 chain inspection, not guest execution

The [25G342 runner inventory][run] showed one ARM64e slice in a universal
file, flags 0x85, seven segments, no imports, and five 16 KiB pages with
USERLAND24 starts in DATA_CONST, AUTH_CONST, DATA and DATA_DIRTY. The segment
with SG_READ_ONLY is DATA_CONST; TPRO_CONST has SG_NORELOC. Do **not** assume
all encoded slots have the same authentication status.

For subtype 0x80000002 the CLI separately prints `userland24-issues` and
`userland24-starts`. A zero issue mask means **only** that a bounded,
read-only slot census is structurally possible. It does not clear any runtime
blocker. Bits: 1 identity/header/entry, 2 layout, 4 table, 8 pointer format or
page shape, 16 page start, 32 unknown, duplicate or missized auxiliary command
or invalid declared table range. The expected order, protection flags,
disjoint ranges and declared file-backed data sections matter. Multi-start lists are not supported.
For declared [linkedit blobs](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L1188-L1202)
and [symbol tables](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L917-L1031),
nonempty spans must be disjoint from one another and the chained fixups,
and must fit in the file-backed LINKEDIT bytes of this slice. Dynamic symbol
group indices are bounded by the symbol count. An invalid auxiliary command
stops the ARM64e starts-table read (bits 32, 4 and 8). No auxiliary payload is
loaded. Command presence, payload semantics, signatures and cache membership
are **not** verified.

The CLI’s `entry7-profile` and the iPad’s **Entry profile** apply the
[entry proof](../entryproof/)’s narrower metadata policy during the same
bounded read. It requires one ARM64-family slice at a 16 KiB-aligned file
offset, a wrapper up to 64 MiB, five starts, and the expected header,
load commands and section records. These are MacPad limits, not macOS
requirements. The `metadata-only` result does not inspect code, individual
slots or a cache. `text_offset` and `text_size` bound the file-backed
`__TEXT,__text` section within the slice and remain zero without a valid
entry there. The proof always recomputes this profile on the independently
authorized bytes; it cannot take a Files or CLI report as authorization.

For explicit immutable local buffers only, `mp_bootloader_count_arm64e` reparses
the metadata, requires one ARM-family candidate, walks strictly forward within
each declared page, and counts plain, tagged (subset of plain) and authenticated
rebases separately. It rejects binds, out-of-range targets, SG_NORELOC targets,
slot crossings and writable slots in zero-fill sections. It does not sign,
strip, relocate, write, execute, expose raw pointers, or validate authenticity.
This optional API is **not** called by the host or iPad inspector. CI exercises
it only against original inert data. The hosted macOS inventory reads page
starts from linkedit, **not** chain words from Apple code or data segments.

[run]: https://github.com/hazerbvisor/MacPad/actions/runs/49177299582/job/151281665990
