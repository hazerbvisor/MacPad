# Nonreturning disk-to-cache restart, in an original ARM64 guest

```sh
sh tests/bootrestart/test.sh
sh tests/bootrestart/test.sh --qemu  # also replay the emitted AArch64 arithmetic
```

The requirements match [bootcache](../bootcache/): Clang (including its
AArch64 assembler), ld64.lld, Python 3, a C11 compiler, and for `--qemu`
a static AArch64 toolchain (`AARCH64_CC`, default `aarch64-linux-gnu-gcc`)
and a user-mode runner (`QEMU`, default `qemu-aarch64`).
The test builds all translation units with
`MP_BOOTROUTE_CACHE_TEST`. It does not enable a route in the iPad app.

The Linux smoke job runs `--qemu` independently of the macOS jobs. It
compares **each** app/layout's arithmetic call count to the interpreter
capture from that build, including repeated blocks. The replay must
produce all eight results and the complete control summary. A second
build with one required translation removed must reject the missing
block even when interpreter fallback produces the same exit code.
This is offline replay of an original fixture, not evidence of live JIT,
an Apple loader instruction or a device boot. The macOS and unsigned
iPad build checks must still pass on the same revision.

## What runs

* The command builds separate input and reference copies of both original
  disk loaders and of the relocation-free [cache entry](entry.s). It
  compares complete bytes before execution. The [split-cache builder](../../cachemap/test_fixture.c)
  places that entry into a private three-member fixture with a matching
  loader UUID. A matching label is not the authorization: the route also
  checks the entire disk and all members against disjoint trusted bytes.
* A single simulated CPU starts in the disk loader, checks its startup
  frame, samples the clock, rebases and seals its own slots, acquires two
  virtual port names and maps the [configured cache](../bootcache/) using
  virtual descriptors, 536 and 294. After all files close, the guest walks
  both headers, locating a single LC_UUID in each and comparing all 16 bytes.
* In the spirit of the published [dyld restart arguments](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1115-L1157)
  and [AArch64 transfer](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L101-L109),
  guest X0–X4 carry the original startup frame address, disk header,
  slid cache base, slid cache entry and continuous launch timestamp.
  Guest code restores SP and executes BR X3. Only at the ensuing fetch
  boundary can the router switch instruction views after checking the
  branch, all five registers, SP, reservation, rights, UUID and seal.
  It does not set the PC or synthesize a return address.
* Cached code reads only the snapshot, a 72-byte startup vector and
  the app's first header page. Its checks include the guest-created config
  page and a cross-member library header. It then walks LC_MAIN **itself**
  and branches directly to the app with argc, argv, envp and apple.
  There is no jump back to disk. By default the cache closes at handoff.
  Stream, port-set and kqueue guests use 2, 39 and 59 app services
  respectively and exit with 42. All mappings and rights must be releasable
  even if stopped at the restart.

## Optional app metadata view

The fourth [app](app.s) is separately linked twice. Only its exact disjoint
pin, plus the restart pin above, opts in to retaining the same private
snapshot until the app stops. App reads are checked by the cache mapper;
stores and instruction fetches never use it. File handles remain revoked.
The app queries the slid base via 294, checks its dynamic page and follows
the single synthetic name through the main index, subcache path trie and
embedded LC_ID_DYLIB. All three names must agree including their terminator.
The app tries an invalid query into the config page (EFAULT), checks the
data is intact, queries again into a second stack word, and copies the
actual embedded install name into its virtual stdout. Its exit code is the
retained page's synthetic file ID, not a result supplied by the test host.
The host separately compares the main and loader pages, library bytes and
config against the original references at restart, handoff and each
resumable app service.

Two layouts and slides, four apps and two CPU budgets give 16 positive
runs. Forty controls cover missing activation, stale cache bytes,
mismatches in both halves of the UUID (including an independently detected
guest comparison omission), wrong restart registers or SP, linking instead
of branching, attempts to revisit disk or old scratch, a store, an SVC,
bad app handoff and interrupted cleanup. Separate preflight assertions
reject aliased, truncated or stale disk pins and a missing cache pin.
Fourteen more controls check disabled view, interrupted app, writes into
config and nominally writable cache pages, a hole read, cache reentry and
a second mapping attempt. View pins also have independent preflight tests.
Optional replay compares PC, SP, NZCV and all X registers with single-step
execution. No executable guest pages are installed on the host.

This reproduces a **calling convention**, not Apple's loader or a working
macOS boot. It does not implement arm64e authentication in this path, cache
interior fixups, actual dylib binding, a region shared among processes,
launchd, live JIT, or any system image authorization. The generated bytes
are local examples, not trusted identities for an external input.
