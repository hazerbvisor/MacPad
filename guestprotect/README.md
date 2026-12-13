# Guest-requested loader protection

Run `sh guestprotect/test.sh`, or `make test-rebase-chain` for both the
host-sealed control and this guest-requested variant. Requires a host C
compiler, Clang, LLVM LLD and Python 3, not an Apple SDK or system binary.

The [published standalone dyld path][start] first rebases itself, then
initializes libc and considers switching to the shared cache. Only **after
ProcessConfig construction** does this revision [lock down][when] its
[read-only data segments][what]. An in-cache loader skips that step.
[The delegate][delegate] calls `mprotect`; XNU lists [BSD 74][number]
and [PROT_READ = 1][prot]. This is a source-backed **request shape**,
not a claim that a particular system build uses this exact direct SVC, or
that the intervening startup work has run here.

## What the check establishes

- The [original ARM64 chain walker](../tests/fixtures/self-rebase-chain/start.s)
  with `MP_PROTECT` reads the SG_READ_ONLY segment command and its full
  virtual extent. It rebases both pointers in guest code and requests
  X16=74, X0=slid segment start, X1=vmsize, X2=1 via `svc #0x80`.
- The monitor uses the [immutable inventory](../image/mp_chain_inventory.h)
  on a fresh, nonzero-slide bootstrap mapping. Each pointer must be written
  exactly once by the mapped interpreter, as a complete eight-byte store
  of the expected value. It records each PC, rechecks the words at the
  request, and accepts only that whole, aligned segment. A matching value
  without a recorded guest store is not sufficient.
- Success drops guest write access **and its ceiling** for that segment.
  It [returns][reply] zero in X0 and X1, clears carry and leaves the
  advanced PC intact. The guest follows both pointers, computes 42, then
  deliberately attempts to zero the first pointer. The test requires a
  fault on that exact STR, unchanged pointers and code, and writable
  ordinary data. No host memory protection is changed.
- Two layouts at two slides report the store PCs, SVC PC, absolute guest
  range and denied instruction PC. Negative controls replace individual
  stores with NOPs, wrong values, partial or duplicate stores. Other checks
  cover host-only writes, prepatches, altered results, invalid provenance,
  aliases, permission increases, partial and overflowing requests.

## Boundary

Use one `mp_guestprotect` per serialized task. Follow the lifetime in
[the header](mp_guestprotect.h) and use its callbacks for **all** guest
accesses to this mapping. The caller supplies a genuine interpreter stop
exactly once. A malformed stop is invalid. Unknown or unsupported requests
stop without a reply; never pass them to the host. This one-way policy is
intentionally narrower than general BSD mprotect. It does not support
function variants, dynamic libraries, authenticated pointers, thread races,
loading Apple dyld, or a macOS desktop.

[start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1360-L1402
[when]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1434-L1443
[what]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1274-L1292
[delegate]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/DyldDelegates.cpp#L1149-L1157
[number]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/syscalls.master#L132
[prot]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/sys/mman.h#L102
[reply]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/dev/arm/systemcalls.c#L495-L570
