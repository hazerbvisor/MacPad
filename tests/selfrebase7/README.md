# Seven-segment self-rebase witness

Use the original assembly fixture only. With the [linker setup](../../fixtures/arm64e/LOADER.md):

```sh
sh fixtures/arm64e/build-loader.sh build/self7 --self-rebase7
sh tests/selfrebase7/test.sh build/self7/mp-arm64e-loader
```

The second command requires an actual linked output, Python 3 and a C11
compiler. A missing input, the older inert profile, or changed guest code
fails the test. The Python step reads one bounded snapshot and pins the
**whole executable section** by SHA-256 and layout. It embeds that same
snapshot as immutable test data. This is not a whole-file identity check:
UUIDs, signing blobs and linker metadata can vary. The C profiler and chain
census independently check the seven-segment shape, entry, fixup directory,
page starts and original words. Both normal and bootstrap mappers must
**still refuse** the file.

Only the test interpreter accesses a private copy. Fetch is restricted to
the pinned code, data reads to the header area, fixup table and five slots.
Each run starts at the linked entry with a nonzero slide and a 2,048-step
budget. The trace counts the final synthetic RET as a fetch, not a PC
advance. Two exact unsupported PACIA sites use [guestauth](../../guestauth/)
with its public test key, only after checking the guest target and modifier.
[QEMU's separate TCG oracle](../pauth-oracle/) independently checks all
four expected signatures. No guest word is a host pointer.

The guest must validate all five slots before signing, write all five
through the interpreter's STR callback, read them back and return 42.
The monitor checks each store PC, opcode, register pair, address, size,
order and full value, then compares **every other byte** to the original.
On each slide, 320 slot and 1,264 fixup-metadata bit mutations must return
64 **before attempting a store or PACIA**. Additional controls cover a
locked first store, short budget, wrong keys, operand/signature corruption
and access bounds. The guest and its PACIA adapter implement only this
source-defined fixture, not arbitrary authenticated instructions, a system
loader, host JIT, or macOS startup.

## Guest-requested sealing

```sh
sh fixtures/arm64e/build-loader.sh build/seal7 --self-seal7
sh tests/selfrebase7/test.sh build/seal7/mp-arm64e-loader --self-seal7
```

This uses a separate code pin. After the five stores the fixture reads the
SG_READ_ONLY segment's range and requests guest BSD 74 via SVC #0x80.
The witness uses [MacPad's trap decoder](../../darwinabi/) and the narrow
[guestprotect policy](../../guestprotect/), not a host syscall or the
format-2-only bootstrap mapping. Only the exact __DATA_CONST page can
change. Both its current permission and ceiling drop from RW to R after
rechecking store PCs and all five slid words. Success clears carry and
X0/X1; the guest verifies that result and all five pointers, sets X0 to 42
and deliberately attempts to zero its first pointer. Here the terminal
instruction **must** be the denied STR, not a RET. The denied instruction
is fetched but not retired; the decoder's SVC recheck is not a CPU fetch.

The test rejects all one-bit changes to the full selector and arguments,
a replay, the wrong stop or PC, missing guest-store witnesses, and each
of five altered results. This is a supervised test guest, not a general
Darwin service or an assertion about a system loader's startup sequence.

## Authenticated guest tail transfer

```sh
sh fixtures/arm64e/build-loader.sh build/call7 --self-call7
sh tests/selfrebase7/test.sh build/call7/mp-arm64e-loader --self-call7
```

A third code pin places the bootstrap at +0x1018 and the six-instruction
callee at +0x1000. It repeats the five stores and protection request. This
time, after five readbacks, the guest reloads the first signed word, forms
its modifier and executes BRAA X16,X17. The stock interpreter must reject
that opcode at the expected PC. A test-only adapter checks the actual
reload, sealed state, full modifier, current slot and guest IA signature
against the independently fixed target. It can resume **only** there. The
callee reads the plain slot in the sealed page, checks it names its own
entry and returns 42. A transfer is counted once, not as a second fetch.

Neither a wrong key, changed PC, absent reload or seal, nor a bit change
in X16 or X17 may reach that callee. On 64 separate runs per slide, one
slot bit is flipped immediately before the final guest LDR. The test must
observe the altered X16, fail authentication and refuse the first callee
fetch. These are fixture semantics, not a general CPU opcode extension.
