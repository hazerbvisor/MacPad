# A guest loader fixes one of its own pointers

Use only this self-authored input. Clang, LLVM LLD, Python 3 and a host C
compiler suffice. The output is data for the interpreter, not a host program.

```sh
sh tests/fixtures/self-rebase/build.sh build/self-rebase
sh tests/fixtures/self-rebase/test.sh build/self-rebase/mp-rebase
```

With no argument the second script builds its own temporary copy. The
[positive integration test](../../rebaseentry/README.md) checks the same
guest at two slides, counts the actual store and tests sealing.

## What is linked

The SDK-free arm64 dylib seed has preferred base zero. LLVM LLD emits an
eight-byte pointer in `__DATA_CONST,__const` to the start of `__DATA,__data`.
The target holds the little-endian words 42 and 0x41544144. The
[builder](fixture.py) checks the symbol, sections, protections, marker and
one zero-import, single-page [chained rebase][chains] (format 2, no next
hop). It replaces the seed's header with a fixture-only `MH_DYLINKER`
envelope. The PC comes from the original `_mp_rebase` symbol. The UUID,
build and fixups commands, four segment commands and all bytes starting
at the first instruction are retained. The UUID labels the seed, not a
signature of this envelope. The ID string is metadata, never a host path.

## What executes

[Guest code](start.s) derives the mapped base, slot and target with
PC-relative references. It requires a nonzero 4 KiB-aligned slide, the
exact unslid word and a 42 marker before storing the slid pointer. It
loads the pointer back, checks it and dereferences it to return 42.
It does not scan the fixups table at runtime. The code knows one slot
and target from its own assembly labels. It is not a general relocator,
Apple dyld, native JIT, or an implementation of guest protection calls.

The [negative test](reject.c) flips each of the 64 pointer bits and
32 marker bits independently. It also tries a zero slide and a second
entry after the original code has already succeeded, before sealing.
All 98 runs must return 64 within 128 instructions, with no attempt
to write. A guest fault is not a rejection. A bad pointer must be
rejected before reading any target bytes. Only the private guest
mappings are changed; no generated binary is needed in source control.

[chains]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/include/mach-o/fixup-chains.h
