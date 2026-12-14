# USERLAND24 relocation proof

Run `sh reloc12/test.sh` from the repository root. For the independent linker
case, first build the [original executable](../fixtures/arm64e/README.md), then
run `sh reloc12/test.sh build/arm64e/mp-arm64e`. The structural checker runs
before the C test. The C test pins the two instructions and both chain words
again and interprets only those original instructions and its own separate
four-instruction guest stub. Never supply an external image.

- `mp_reloc12_read` decodes [format 12](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h)
  from an immutable caller-supplied data section. Plain rebases use all 43
  offset bits; authenticated records retain the 32-bit offset, key class,
  16-bit diversity and address-diversity bit. No imports, binds, high-byte
  tags or multi-start lists. At most 128 slots over 16 contiguous 16 KiB
  pages. Each 8-byte slot fits one page, and every target must name an aligned
  instruction in one earlier, disjoint text span. This is not a Mach-O parser.
- `mp_reloc12_apply` requires a fresh copy of the data and a separate **trusted**
  expected manifest. Do not generate that manifest from the input being
  checked. Preparation compares each field, signs IA/address-diverse records
  with the [synthetic guest key](../guestauth/README.md) and stages ordinary
  guest addresses. Other auth cases fail closed. No destination writes occur
  until the entire chain passes. The caller supplies stable, disjoint buffers
  of the stated sizes and serializes access; this is not concurrent atomicity.
- Tests check slides 0 and 0x200000. First, the host verifies the signed word
  and the interpreter enters via the **ordinary** slot. Separately a guest
  stub computes the signed slot address with ADR, loads it with LDR and blends
  the modifier with MOVK. The unmodified CPU stops at an unsupported
  `BRAA X16,X17`. Only the test adapter emulates that exact word and PC:
  it checks the full modifier and complete signed value against the pinned
  target before continuing at that target. Both paths return 42. A stale
  slide, changed modifier, unsigned substitution or any single flipped bit in
  the signed word must stop before the first target instruction fetch.

This does not add general CPU pointer authentication, JIT execution, a macOS
loader, or an exception to the public bootstrap admission checks. No host
pointer, Apple key, host page permission or system binary is involved.
