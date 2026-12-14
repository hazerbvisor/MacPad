# Linked loader, file-backed cache call and app in one guest

```sh
sh tests/bootcache/test.sh
sh tests/bootcache/test.sh --qemu  # optional offline AArch64 emitter replay
```

The build uses Clang, ld64.lld and Python 3 for the original Mach-O
fixtures, plus a C11 compiler for the host. The optional replay uses
`AARCH64_CC` and `QEMU`, as in [cacherequest](../../cacherequest/).
There is no Apple binary, host executable mapping or iPad capability grant.

This and the [restart test](../bootrestart/) compile **every** translation unit with
`MP_BOOTROUTE_CACHE_TEST`. Do not mix object files built with different
flags. The ordinary [bootstrap router](../../bootroute/) does not contain
these cache call gates or service 536. No fixture broadens the loader's
existing Mach-O or pointer-format acceptance.

## One uninterrupted virtual CPU

* The linked `--combined-cache` loader starts at its own LC_UNIXTHREAD.
  It checks the startup frame, samples the guest clock and trace, performs
  its own two chained rebases and obtains guest task and reply names.
* After the empty 294 result, [guest code](../../cacherequest/probe.s)
  opens three registered members, reads their 16 KiB headers, builds
  seven member mapping records and requests 536. In the optional
  `--combined-cache-config` variant, it first reclaims one aligned page
  from its two pread buffers, clears it and fills a synthetic [v3
  header](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/common/DyldSharedCache.h#L200-L221)
  with artificial flags, IDs and a virtual path. It appends the final
  -1 descriptor and eighth mapping. Only the reserved interval
  and independently pinned member set can map. The guest closes all
  four descriptors before querying 294 again. A successful query revokes
  the file table and enables the loader's private cache reads.
* In the configured variant, the guest overwrites its source immediately
  after 536. It then locates the copied page by the slid header, compares
  its header and path, and stops on any mismatch. The harness independently
  checks the whole snapshot, including the zeroed tail.
* The guest derives a slide and target from that result. A BLR into the
  exact validated entry produces a cache-call boundary. Cache code can
  fetch only its pinned text, read only cache data, and write only its
  private RW mapping. It cannot call a service. The [original
  fragment](../../cachemap/probe.s) follows the dependent image index
  and updates one private word. A real RET, same SP and unchanged guest
  link allow a return to loader code.
* The guest checks the result, requests read-only protection and finds
  its app entry. The route checks the original handoff conditions and
  drops the private cache before switching to the app. The app either
  writes its argument byte or uses [guest rights, port sets and local
  FIFOs](../../guestports/) and writes the byte observed through IPC.
  Both exit 42. The host never assigns an entry, return PC or result at a
  transition. Access-set changes happen at stopped guest boundaries, not
  during backend lookahead.

Two linker layouts and two test slides run both apps with and without
configuration, single-stepped and sliced. The optional replay compares
emitted arithmetic with the interpreter. It deduplicates the four variants'
repeated arithmetic before generation; its separate `MP_REPLAY_BOOTCACHE`
build allows 256 distinct arithmetic blocks and 2048 trace lines. The
default replay limits remain 128 and 1024. Thirteen controls per layout cover
missing activation, early/duplicate requests, changed member text, wrong
permissions, live descriptors, a skipped call, wrong target, non-linking
branch, non-return branch, disallowed cache data and service accesses,
and teardown right after mapping. The configured layouts add four controls:
a missing independent pin, stale final byte, request overlapping executable
code, and a forbidden guest write to the page. Each also repeats the live
guest SVC on private state, toggling every one of 480 final-record bits,
then refusing the page copy. None may publish a snapshot.

The cached arithmetic **call and return** is a test protocol, not dyld's
actual nonreturning restart. The optional page does not detect hardware
capabilities, read a host filesystem identity or implement a general dyld
configuration parser. There is no sliding of interior pointers, application
dependency binding, launchd, or macOS boot.
A successful offline replay does not establish live JIT or device speed.
