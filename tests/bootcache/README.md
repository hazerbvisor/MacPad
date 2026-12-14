# Linked loader, file-backed cache call and app in one guest

```sh
sh tests/bootcache/test.sh
sh tests/bootcache/test.sh --qemu  # optional offline AArch64 emitter replay
```

The build uses Clang, ld64.lld and Python 3 for the original Mach-O
fixtures, plus a C11 compiler for the host. The optional replay uses
`AARCH64_CC` and `QEMU`, as in [cacherequest](../../cacherequest/).
There is no Apple binary, host executable mapping or iPad capability grant.

Only this test compiles **every** translation unit with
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
  seven mapping records and requests 536. Only the reserved interval
  and independently pinned member set can map. The guest closes all
  four descriptors before querying 294 again. A successful query revokes
  the file table and enables the loader's private cache reads.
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

Two linker layouts and two independently chosen test slides run both
apps single-stepped and sliced. The optional replay compares emitted
arithmetic with the interpreter. Its separate `MP_REPLAY_BOOTCACHE` build
allows 256 distinct arithmetic blocks and 2048 trace lines, while the
default replay limits remain 128 and 1024. Thirteen controls per layout cover
missing activation, early/duplicate requests, changed member text, wrong
permissions, live descriptors, a skipped call, wrong target, non-linking
branch, non-return branch, disallowed cache data and service accesses,
and teardown right after mapping.

The cached arithmetic **call and return** is a test protocol, not dyld's
actual nonreturning restart. There is no dynamic configuration, sliding of
interior pointers, application dependency binding, launchd, or macOS boot.
A successful offline replay does not establish live JIT or device speed.
