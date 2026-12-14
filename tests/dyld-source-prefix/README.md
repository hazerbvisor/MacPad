# Offline build of the published dyld entry prefix

This is a local reference for MacPad’s ARM64 interpreter, not a launcher.
It executes the opening statements of Apple's published dyld C++ in a
private test address space. It does not execute any shipping software
or claim a macOS boot.

## Run

Read the [Apple Public Source License][apsl] and obtain Apple's
[public source at fd8d0c4d][source] into a local directory. The test does not
download anything, does not need a macOS SDK, and rejects changed files by
SHA-256 before it extracts or compiles source.

    CLANG=clang LD64=ld64.lld sh tests/dyld-source-prefix/test.sh PATH_TO_PUBLIC_DYLD_SOURCE

The script uses Python 3, Clang, a Mach-O LLVM linker and a host C11
compiler. If the Mach-O linker is named only *lld*, set LD64=lld.
CC and CFLAGS control the host checker; an optional RUNNER accepts the
path to an ARM64 user-mode emulator for a cross-built host checker.
This opt-in check is not part of the normal app build or CI.

To go through the actual dyld cache flag check, provide Apple's separate
[pinned XNU source tree][xnu] as a second directory:

    CLANG=clang LD64=ld64.lld sh tests/dyld-source-prefix/test.sh PATH_TO_PUBLIC_DYLD_SOURCE PATH_TO_PUBLIC_XNU_SOURCE

This variant verifies the XNU license and the SHA-256 of mach-o/loader.h.
It also checks the SHA-256 of the additional dyld C++ source and class
headers. The extractor compiles the exact flags definition and header
layout from XNU, the needed public dyld inheritance declarations, the
real [MachOFile::inDyldCache][is-cache] body, and the unmodified branch in
[start][entry]. Only this optional variant continues past the original stop.

Only MacPad's extractor and test code are checked into this repository.
The script retains Apple's notices, identifies the modified excerpt,
and copies the license next to the temporary source. Its generated
Apple-source files and all resulting objects and executables are for
local testing only. Do not commit or distribute them or publish them
as CI artifacts. The compiled ARM64 image is readable data inside an
isolated test checker; it is not part of the GPL-distributed app.
No loader accepts a user-supplied binary through this test.

## Evidence and limits

- **Compiled unchanged:** [dyldStartup.s][asm], with ARM64 macOS settings.
- **Exact source statements:** native [start][entry] through the call
  to [getDyldMH][self], as well as the public [marker][marker] and
  [kt_arg][trace-h]. The extractor retains the source statements unchanged
  and inserts a private stop right before the call to inDyldCache.
  The test links its own minimal declarations and does not build the rest
  of the translation unit.
- **Modeled boundaries:** the clock fallback and kdebug adapters use
  MacPad's existing virtual commpage and services, not Apple's libc,
  XNU, host tracing, or any device interfaces. The trace adapters model
  only a private enabled/disabled bit and the numeric startup marker.
  A string trace, unsupported instruction or unrecognized trap fails.
- **Expected observation:** 36 runs at two image slides and two stack
  alignments pass. XNU-style argument addresses survive the assembly,
  X3 selects the supplied timestamp instead of a clock trap when nonzero,
  a changed sleep offset forces a re-sample, the numeric startup event
  appears only when both trace checks permit it, and the computed
  Mach-O header address matches the actual slid base. The checker stops
  immediately after the private observation trap. It never resumes it.

### Cache flag variant

The only newly readable image data is this source-built object's
32-bit flags word. It remains immutable in guest memory. The clear
flag reaches an explicit stop at the unresolved rebaseSelf call; the
one-bit-set control skips that call and stops before dyld initializes
its metrics. Changing the bit in this executable is just a branch
control, **not** a valid cached dyld or evidence of a shared cache.
Both sides retain the clock, trace and assembly checks. Expect 72
stops, plus four first-read fault controls which must not reach either
stop. No instructions inside rebaseSelf are credited.

Neither variant tests relocation, initializeLibc, pointer-authenticated
shipping code, shared cache restart, a GUI or device JIT. Apple's
published [native link configuration][archives]
links against SDKROOT/usr/local/lib/dyld archives that aren't in this
release. A source-prefix test does not replace those dependencies or
authorize any Apple image. It leaves the shipping-image admission gate
and all app wiring unchanged.

[source]: https://github.com/apple-oss-distributions/dyld/tree/fd8d0c4d52320ebf64db34f3cb280310d905c5ae
[apsl]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/APPLE_LICENSE
[asm]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L85-L90
[entry]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1357-L1379
[self]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L115-L131
[marker]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/Tracing.cpp#L125-L139
[trace-h]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/Tracing.h#L112-L142
[archives]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/build-scripts/configure-dyld-archives.sh#L11-L24
[xnu]: https://github.com/apple-oss-distributions/xnu/tree/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea
[is-cache]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/MachOFile.cpp#L329-L331
