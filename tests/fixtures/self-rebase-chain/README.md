# Guest-walked rebase chain

Run `sh tests/fixtures/self-rebase-chain/test.sh` with a host C compiler,
Clang, LLVM LLD and Python 3. To retain both original guest inputs:

```sh
sh tests/fixtures/self-rebase-chain/build.sh build/self-rebase-chain
sh tests/fixtures/self-rebase-chain/test.sh build/self-rebase-chain
```

## What actually runs

Unlike the [single-slot test](../self-rebase/README.md), the original
[ARM64 guest](start.s) locates its fixups command by walking its own
Mach-O header. It bounds the table against the file-backed linkedit range,
checks its [zero-import page description][format] and reads the first
offset from `page_start`. A 12-bit `next` field advances in four-byte units.
The guest validates both encoded words and their marker values **before**
the first store. It writes the two slid guest addresses, reads both slots
back and dereferences them to return 17 + 25. No host fixup call supplies
the addresses or result.

The [builder](fixture.py) reuses header checks from the earlier fixture.
It validates each LLVM-linked dylib seed and replaces only the original
header envelope, retaining the seed UUID, linked code, pointer words and
chain metadata. The two layouts differ in header padding, fixups command
order, first-slot offset (8 or 16 bytes) and next stride (4 or 6 units).

## How to tell a real walk from a hard-coded answer

- Both layouts execute at two nonzero slides. The [host test](check.c)
  observes guest reads and checks both guest stores against the source
  layout and the [independent inventory](../../../image/mp_chain_inventory.h).
  The store must land in the right slot with the right value. Guard words
  and markers must survive. Locking before entry faults at the first
  successful run's corresponding store PC; locking after return blocks
  further changes to either pointer.
- An additional positive control moves the two slots to opposite ends of
  the constant section and updates the chain in a scratch copy. The **same
  guest instructions** must now write to those new locations. No file is
  edited on disk.
- Each layout gets a zero-slide case and 832 independent bit flips covering
  all 80 metadata bytes, both encoded pointers and both 32-bit markers.
  The negative runs skip the host inventory. Each must reach guest return
  64 within 512 instructions with no attempted store. Faults and timeouts
  are not valid rejections.

This is a fixed four-segment, nine-command guest profile, preferred base
zero, one 80-byte table, one page and exactly two plain format-2 records
targeting two known data markers. The mapper validates segment bounds.
The guest rejects premature termination, misaligned or out-of-section
steps, extra hops, binds, tags and reserved fields. It does not implement
general dyld, authenticated pointers, imports or real application launch.
The host controls the seal in this control run. The no-argument test also
builds a separate [guest-requested protection variant](../../../guestprotect/).
Only use the self-authored inputs above.

[format]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/fixup-chains.h#L31-L69
