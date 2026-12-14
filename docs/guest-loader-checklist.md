# From a private dylib to guest dyld

`make test-linked` proves that MacPad's own linker can run [our probe](../fixtures/dynamic/README.md). After host fixture fixups, an original
guest stub calls the initializer and branches to the app entry. The
[hosted read-only check](https://github.com/hazerbvisor/MacPad/actions/runs/49177793316/job/151283235582)
identified Apple's macOS 25G342 loader as ARM64e with seven segments and
five format-12 page starts. This verifies its metadata, not execution or
the identity of any locally supplied Apple image. No real guest boot or
physical iPad test has passed.

## Before running any Apple code

- [ ] Pin one authorized macOS build locally. Record the OS build, dyld image UUID, platform, CPU type and raw subtype, cache flavor, main cache UUID and ordered member UUIDs. Do not commit guest bytes, private paths or device logs.
- [ ] The [fixture mapper](../image/mp_image.c) accepts only thin ARM64, subtype **0** (`ARM64_ALL`). [XNU distinguishes](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/machine.h#L359-L367) V8 (1) and arm64e (2 plus capability bits). Reject unsupported slices and authenticated fixups explicitly. An M4 host does not confer guest ABI support.
- [ ] Match the main [cache header](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_cache_format.h#L28-L96) against that independent manifest, not the dyld image UUID. Match each [subcache](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/dyld_cache_format.h#L548-L558) by UUID and VM offset. Check ranges, protections, slide and fixup formats. Remove or swap one member: fail by identity **before executing**.

### Read-only inspection on the authorized source Mac

The [preflight tool](../tools/README.md) prints only selected Mach-O and cache
identity metadata from explicit local paths. It does not launch, copy, or send
a system image. Reporting `arm64-fixture-only` is not a compatibility verdict;
`unsupported-arm64e` means this runtime does not support that slice. Do not
change signing, authorization, or security settings to get a passing result.
Use `--loader` to list specific known fixture-mapper blockers. This role always
returns `not-admitted`, even when the list is empty. Keep the report local
unless you choose to share the metadata.

A real build must still pass mapping and relocation checks that these original
fixtures do not implement. In particular, [modern dyld path lookup][trie]
uses a cache trie rather than treating a canonical row scan as sufficient,
and [newer mapping and slide metadata][slide] must be understood before guest
fixups. [Authenticated formats][auth] are not supported by MacPad. The standalone fixture mapper also rejects
arbitrary loader load commands and writable linker data. The opt-in
[original rebase test](../tests/rebaseentry/README.md) allows one constrained
private layout so a guest fixture can do its own pointer fixup before a host
lock. It does not admit Apple's loader. Never feed a real image to the fixture
test or treat inspection as authorization to execute it.

## Entry and proof

- [ ] Before claiming that Apple's actual standalone loader ran, observe its
  [self-rebase][self-rebase] on one authorized, independently pinned slice:
  start at its checked guest entry at a nonzero slide, and match a retired
  guest store to a validated chained slot and expected slid target. Bytes on
  disk and executable guest text must remain unchanged. Report the first
  unsupported instruction or service with image-relative PC and stop. A
  separate test must observe the guest's protection request and verify that
  later writes to the locked data fail. The original fixture's host lock
  does not satisfy this requirement. Published standalone dyld obtains a timestamp and
  records an early trace before rebase; a selected guest may stop even before its
  first write. Do not classify a successful fixture clock or an available host
  clock as a verified Darwin startup path.
- [ ] Mirror [XNU's loader handoff](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/mach_loader.c) to the guest dynamic linker's entry, not the app's `LC_MAIN`. Validate executable mappings and distinguish bootstrap dyld from a later in-cache handoff.
- [ ] At initial SP, pack guest words in [Darwin order](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/dyldStartup.s#L23-L85): main header address, argc, argv, NULL, envp, NULL, apple, NULL. Strings are guest-owned and NUL-terminated. Use the build's [apple parameters](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/DyldProcessConfig.cpp#L603-L638), including `executable_path`, not Linux auxv. ARM64 dyld saves SP into X0 then aligns SP to 16 bytes. [Calling main](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/dyldMain.cpp#L1338-L1353) with argc/argv/envp/apple is later.
- [ ] Trace guest dyld resolving a system dependency from the pinned cache into a self-authored program that actually imports it. Record the retired guest call target and return, the matched image/offset, result and exit. Withhold one cache member and require explicit failure, no import call, and no host fallback. No host symbol substitutions. Bound instructions and time; report the first unsupported operation and guest-relative PC.

## Reusable tests

- [x] **Original loader input test:** pair the [startup frame](../startup/README.md) with an original ARM64 stack reader. Start with only PC/SP, poison X0–X3, and validate the header, `argv[1]` and apple vector in guest code. Corrupt a terminator and supply an unmapped pointer separately. Require rejection or a bounded fault, not a host crash. This needs no Apple files.
- [x] **Shared-map thread fixture:** `make demo` checks distinct [guest thread data](../cpu/README.md) through a yield and return in two scheduled contexts. This is not Darwin thread creation.
- [ ] Reuse one fresh token per run, including through both thread contexts. Read the token from a guest-only read-only mount; writes and path escapes must fail. Echo it through a named guest service; after shutdown, stale rights must fail within a deadline.
- [ ] On a [signed physical iPad build](https://developer.apple.com/documentation/xcode/running-your-app-on-simulated-or-physical-devices), have guest input change the displayed token once per key event. Verify resize, resume, cancellation and a clean restart. Use the interpreter with ordinary app permissions. A host redraw or unsigned CI build does not satisfy [desktop acceptance](bringup.md).


[trie]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.cpp#L304-L340
[slide]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/SharedCacheRuntime.cpp#L308-L360
[auth]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.cpp#L2492-L2566
[self-rebase]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1114-L1194
