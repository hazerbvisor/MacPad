# Local image preflight

Use Python 3.9+ on an already authorized local Mac installation. Enter the
build number from **About This Mac** yourself; the tool does not discover it.
The example build is illustrative. Supply only files you are authorized to
read, without elevated privileges.

```sh
python3 -I -B tools/macpad_preflight.py --build 25G83 \
  --loader /usr/lib/dyld --image /sbin/launchd
```

If available as a regular local file, append `--cache /explicit/path/to/cache`
to report that **one file's** UUID. No cache path is inferred and no subcache
is opened automatically. If a file is unavailable or a symlink, omit it or
specify a readable regular file directly. No image extraction is required.

This is a header inventory, **not a compatibility or signature check**. A
successful read does not imply the image can be mapped, linked or launched.
Each element of `images` corresponds to one `--image` in order; its list
contains declared ARM64 slices only. The following `--image` example uses a synthetic
arm64e header with high subtype capability bits. An unsupported subtype still
returns a metadata report and exits 0:

```json
{"build":"fixture","images":[[{"uuid":"00010203-0405-0607-0809-0a0b0c0d0e0f","raw_subtype":"0x80000002","runtime_subtype":"unsupported-arm64e","filetype":7,"entry":{"command":"LC_UNIXTHREAD","flavor":6,"count":68,"pc":"0x123456784000"}}]]}
```

* File types 2, 6 and 7 mean executable, dylib and dynamic linker. Missing
  UUIDs or entry commands are `null`. `LC_MAIN.entryoff` is a slice-relative
  file offset, while a thread PC is the raw unslid virtual address.
* `arm64-fixture-only` identifies the subtype accepted by MacPad's fixture
  mapper, not proof of compatibility. Other subtypes, including arm64e
  regardless of high capability bits, are explicitly unsupported. No pointer
  bits are stripped and no instructions are executed.
* Neither file paths nor arbitrary file strings are included in the report.
  The tool opens regular files read-only, checks the final component without
  following symlinks and uses positional reads (32 bytes per read, 64 KiB
  aggregate per file). It reads declared metadata fields only. No extraction,
  image copy, network operation, output file or permission change. Review the
  printed identifiers before sharing; they are not proof of authenticity.
* Limits: eight images, 32 fat records per image, 4,096 commands and 1 MiB
  of command span per slice, eight thread-state records per entry. Recognizes
  little-endian 64-bit ARM Mach-O, both fat table widths and ARM64-family
  dyld v1 cache headers. Invalid metadata, missing inputs, read limits and
  unavailable files fail without partial reports (exit 1; usage errors exit 2).

## Bootstrap loader blockers

Use `--loader PATH` once instead of or alongside `--image` (eight inputs
total, excluding the optional cache). The tool reports `loader.status` as
**`not-admitted` unconditionally** on every successful loader inventory.
Each `loader.slices[]` record adds a sorted list of observed `blockers`.
These are mismatches with [MacPad's fixture mapper](../image/mp_image.c),
not errors in the supplied OS or instructions to modify its files.

* `unsupported-arm64e` and `unsupported-subtype` refer to the raw guest ABI.
  A universal file adds `requires-thin-image` even if one slice is plain ARM64.
* `loader-lc-uuid-unsupported` and `loader-chained-fixups-unsupported`
  specifically describe **loader** commands, not the app/dylib code path.
  Other unrecognized commands yield `unsupported-load-command`.
* `extra-segments` or `extra-sections` identify layouts beyond the original
  loader's single `__TEXT,__text` section and sectionless `__LINKEDIT`.
  Labels from the file are compared locally, not printed. Checks also cover
  the expected role, header flags, command counts and selected required fields.

An **empty list** means only that this limited scan found no known mismatch.
It does not establish the build, validate mappings, thread state, fixup targets,
signatures, cache membership or guest execution. No input is cleared to run.
The optional cache UUID identifies that file, **not** the embedded dyld image.
See the [separate guest loader prerequisites](../docs/guest-loader-checklist.md).

## Checks

`sh tools/test.sh` uses only self-authored metadata. With previously built
MacPad fixtures, also run:

```sh
sh tools/test.sh build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib \
  build/dyld-start/mp-dyld
python3 -I -B tools/macpad_preflight.py --build fixture --loader build/dyld-start/mp-dyld
```

Layout references: [Mach-O load commands](https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h),
[ARM64 subtype](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/machine.h),
[ARM64 thread state](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/arm/_structs.h),
[fat tables](https://github.com/llvm/llvm-project/blob/main/llvm/include/llvm/BinaryFormat/MachO.h)
and [cache header](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_cache_format.h).

For split shared-cache installations, see [shared-cache inventory](cache-inventory.md).
It checks explicitly provided members and loader metadata without mapping or running
them.
