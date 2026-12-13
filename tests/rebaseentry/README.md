# Original bootstrapping loader's first private store

`make test-rebase-entry` generates an original ARM64 Mach-O with Clang and
LLD, validates its linked pointer metadata, then enters its checked Mach-O
loader entry at two nonzero guest slides. It does not ingest Apple images.

The ordinary mapper must still reject this image. The separate fixture profile
allows instruction fetch only inside mapped, immutable `__text`. It keeps
ordinary and read-only-after-fixups data non-executable. The host does not
change the pointer. A [host-side inventory](../../image/chain-inventory.md)
independently checks the source bytes and compares the supported chain's
expected slot and target before running the original guest. Success requires one eight-byte guest store in the
intended slot, a result equal to the independently checked slid target, a
return of 42, unchanged original bytes, and refusal of a subsequent store
after locking. A fresh map locked before execution must fault at the same
guest store PC and leave that pointer unchanged. The lock is host-initiated
in this test; it is not a guest Darwin protection call.

The trace reports guest addresses and an image-relative store instruction
offset. No executable host memory, signing changes, Apple binaries, or
actual cached loader or iPad execution are used. See
[the next real-image proof](../../docs/guest-loader-checklist.md).
