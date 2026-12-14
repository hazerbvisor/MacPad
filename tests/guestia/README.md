# Isolated IA instruction and provenance overlay

```sh
sh tests/guestia/test.sh
# Add the genuine linked output of the original --self-call7 assembly:
sh tests/guestia/test.sh build/call7/mp-arm64e-loader
```

This is a second, **test-only** consumer of the [self-call7](../selfrebase7/)
fixture. There is no image entry point in the adapter. The linked test pins
the executable section using the existing SHA-256 check, inventories its
segments, and asserts that both ordinary and bootstrap loaders still reject
it. No system binary, host pointer authentication, executable allocation or
host syscall is needed.

## Architectural subset

The stock mapped CPU still stops on unsupported instructions. The overlay
steps it once and recognizes only the register encodings for PACIA Xd,Xn
and BRAA Xn,Xm. See the [QEMU A64 decoder](https://github.com/qemu/qemu/blob/v10.0.0/target/arm/tcg/a64.decode)
and [guest-key arithmetic](../../guestauth/). Successful PACIA updates
only Xd and advances PC by four. Successful BRAA preserves all registers
and flags, including LR, and changes PC without linking. Each consumes one
guest step. A lower-48-bit, TBI-off guest with a supplied, nonzero test IA
key uses the same QARMA5 primitive as the [separate oracle](../pauth-oracle/).
A failure stops the test without retiring the instruction; this **does not**
model architectural fault/poison behavior. No SP, ZR, same-register pair,
hint, other key, BLRAA, return authentication or general PAuth support.

## Extra fixture policy, not CPU behavior

* The test owner must authorize immutable code and supply a separate
  manifest. Reparse the original USERLAND24 IA section and compare **all**
  fields before using any target. Caller-approved spans and memory
  callbacks remain the authority; this code never maps or admits images.
* An observed 64-bit unsigned-offset LDR of a raw slot marks its register.
  ADD using that word's UXTW and the checked slide base produces a candidate.
  Only this candidate and the complete slot/diversity modifier can be signed.
  A genuine STR from that signed register or an observed MOV copy installs
  it. Unclassified intermediates discard evidence even on equal register bits.
* The trusted owner must handle the guest SVC, validate its request and
  narrow guest protections. Only a suspended, completely installed and
  reverified set can proceed. The synthetic test models the handoff; the
  linked test decodes the guest's BSD 74 request and closes all five slots
  in its private mapper. This is stricter than the single page it requests.
* A fresh signed LDR, at most two non-clobbering modifier moves, and a
  full signed value, modifier and current-slot check are required for BRAA.
  Never derive the destination by removing signature bits. Only an
  authenticated transfer can fetch a manifest entry. This is not a
  general control-flow integrity scheme for interior instructions.
* One serialized private owner, no aliases, no external memory changes;
  discard the whole private copy on failure. No rollback of earlier valid
  guest stores, general register tainting, concurrent mappings or imports.

The generated suite spans X0 through X30, distinct code and data layouts,
448 one-bit rejection cases and stale/wrong-origin controls. The linked
test independently checks both slides, signed vectors, all non-slot bytes,
the **836 fetch / 96 read / 5 write** trace and RET42. Its target and actual
GPRs come from the matched plan and instruction stream, not PC dispatch.
Neither test exercises an Apple loader, launchd or macOS startup.
