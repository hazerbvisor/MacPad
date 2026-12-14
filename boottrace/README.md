# What counts as a guest relocation?

## Repeat the original fixture (host test)

From the repository root with a C compiler, Clang, LLVM LLD and Python 3:

```sh
git rev-parse HEAD
make test-rebase-entry
shasum -a 256 build/self-rebase/mp-rebase
# Optional independent check of the store instruction:
llvm-objdump --macho --disassemble build/self-rebase/mp-rebase
```

- [ ] Save the revision, fixture digest and **both** `original rebase:` lines.
  Require distinct `guest_base` values but identical `store_pc_offset`,
  `slot - guest_base` and `target - guest_base`. The offset is from the
  image base, not the entry PC. Match it to `str x12, [x11]` in this build.
- [ ] Require `writes=1 const=read-only` twice **and** the final PASS with
  exit status zero. The [harness](../tests/rebaseentry/main.c) checks the
  original slot before execution, records the guest PC on a successful
  eight-byte write, and requires a return value of 42 through the relocated
  pointer. The **host** then seals the mapping and checks a denied rewrite.
  The seal-first run must fault at the same store with zero writes and an
  unchanged slot. It has no positive trace line.

This is a purpose-built, single-slot loader. It does not run Apple's dyld,
test a complete relocation phase or demonstrate a guest-requested seal.

## Guest-requested protection (separate original fixture)

Run `make test-rebase-chain`. For the [protection variant](../guestprotect/),
check both guest stores, the loader's SVC PC and exact read-only segment
range, and the denied guest STR after successful reads. A passing test does
not establish that Apple's loader reached or requested protection.

## Evidence still needed for real dyld

- [ ] On an authorized source Mac only, inventory a readable regular file:
  `python3 -I -B tools/macpad_preflight.py --build "$(sw_vers -buildVersion)" --loader /usr/lib/dyld`.
  [Preflight](../tools/README.md) is read-only. Exit 0 still means
  `not-admitted`. Never feed system images to the fixture harness.
- [ ] Before execution, independently match the [build and cache manifest](../docs/guest-loader-checklist.md).
  Distinguish the standalone loader UUID, in-cache loader identity and cache
  member UUIDs. Stop on unsupported subtypes, missing members or mismatches.
- [ ] Trace task, mapping generation, image identity and guest-relative PC
  from the validated loader entry through each retired fixup store. Compare
  the slot's initial encoding and resulting guest address to independently
  decoded chain metadata. Count host writes separately. A fetch, failed
  store or host patch is not a guest relocation.
- [ ] Verify all expected fixups before crediting a guest protection request.
  Record its caller PC, range, resulting permissions and denied write.
  [In-cache startup may skip self-rebasing][cache]; record that handoff
  separately. Stop on a trace gap or timeout and report the last verified PC.

## Stock iPad check (separate result)

- [ ] On a signed physical build of the same revision, record model and OS.
  Follow the [device checks](../ipad/README.md): verify the four colors,
  swap only the top pair, then rotate and resume without another tap.
  **Texture verified** is GPU readback; inspect the screen independently.
- [ ] For desktop evidence, correlate a guest WindowServer frame ID with
  its presented drawable and a subsequent guest-input-driven frame. Neither
  the color test nor an unsigned CI build demonstrates this.

[cache]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1370-L1379

## First terminal failure of the original restart route

Run `sh tests/bootrestart/test.sh --first-stops` to reproduce a bounded
report with each of the test's original fixtures. For example:

```text
synthetic bootrestart layout=0 mode=22: first-stop/v1 phase=cached-loader reason=unsupported-insn pc=cache+0x100 access=none svc=none
```

The same formatter reports a standalone loader, cached loader or app stop
based on the route's active execution phase. It takes a sticky terminal
event before route close, even after its cache mapping is freed. It emits
the image-relative instruction, trap or attempted target within the
checked text span; for rejected handoff it can name the checked app entry
as a **target**, not a retired instruction. A fetch into inactive code,
unmapped space or padding reports `outside`. No registers, absolute
addresses, instruction bytes, paths or payloads are printed; a verified
trap may expose only a bounded canonical syscall number or a fixed class.
No output is produced for a slice's instruction limit, caller interruption
or normal guest exit. The outer test retains its own independent ceiling.

The formatter reads no guest bytes and makes no authorization or success
decision. Callers still need a trusted, matching image revision to
interpret offsets. These controls do not have a route to real macOS.
