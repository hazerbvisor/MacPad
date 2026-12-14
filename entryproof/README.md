# Isolated loader entry proofs

Run `sh entryproof/test.sh` with a C11 compiler and Python 3. The tests
supply their own original data. There is **no default authority**, guest
file argument, device hook or route from the metadata inspector to execution.

The two original one-word checks allow just the SP-to-X0 move predicted by
[Apple's published ARM64 entry](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L85-L90).
Other instructions, including authentication instructions, fail before
interpretation. The interpreter must fetch once, stop at its one-instruction
budget, advance PC by four, copy the initial SP to X0, and change nothing
else. No data accesses, host executable mappings, service dispatch, JIT or
continuation. Only relative offsets survive success; failures clear output.
This is not proof of stack contents, self-rebase, live dyld or macOS boot.

## Plain ARM64

`mp_entryproof_check` requires [bootplan](../bootplan) to validate an
independently pinned numeric mapping at a nonzero slide. The trusted issuer
must authenticate and authorize the exact immutable slice, match its metadata
and cache to the manifest, and supply the four unchanged entry bytes.
The plan compares provided hashes; it cannot attest them. The test uses a
sparse byte vector, not a Mach-O or a system file. The ARM64e profile below
is **still rejected** by this plan and the normal runtime.

## Seven-segment ARM64e

`mp_entryproof7_check` is a separate, interpreter-only check. A trusted local
owner must authorize this operation on an immutable whole wrapper and verify
its build, wrapper, selected slice and complete ordered cache set against
independent, authenticated expectations. This includes verifying guest
reservations. The [identity7](../tools/identity7/) content comparison can
supply a snapshot, **not** permission: a report, UUID or fingerprint obtained
from the candidate is not a trust anchor. The only authority here is private
to the original test. No Apple image has been admitted or run.

After explicit authorization the check reparses those same bytes. It requires
one ARM64 slice, raw subtype `0x80000002`, flags `0x85`, the seven ordered
segments and section attributes, a file-backed RX thread entry, bounded
auxiliary commands and a read-only [chain census](../bootloader/) across
five USERLAND24 pages. It neither rewrites slots nor treats signed pointers
as plain. The app, full cache, loader and stack reservations must be 16 KiB
aligned, nonoverlapping and below the 48-bit ceiling. Nothing is mapped.

The [25G342 inventory](https://github.com/hazerbvisor/MacPad/actions/runs/49263406249/job/151671052534)
is a metadata reference only. The policy deliberately narrows some details
(e.g. command lengths and section layout) and may refuse a real file.
The entry is derived again and checked against the pin, never hardcoded to
the observed `0x49c0`. The FAT offset adjusts the byte read, not the guest
PC; the slide adjusts the guest PC, not the read. The callback cannot choose
the instruction.

`fixture7.py` constructs original thin and FAT wrappers with entry `0x4230`
and three inert cache members. It checks fixed identity7 fingerprints,
rejects changes to each input, replaces and removes every path, then embeds
the retained bytes, identity and cache bounds into the temporary C test.
The test compares against a separate original, checks four slides, and
exercises denials for missing trust, changed references, invalid reservations,
malformed metadata, unsupported chain slots and all single-bit entry changes.
No system files, signature validation or cache mapping are involved.

## Separate ARM64e assembly-to-C boundary

`mp_entryproof7_check_start` has its **own** authorization callback. A
one-word grant never permits this check. In addition to the seven-segment
identity, cache and reservation requirements, an owner has to independently
pin the exact C entry offset and authorize the same immutable guest stack
and expected main image header. Identity7 does **not** supply that target
or permission. No production authority or app wiring is provided.

This check models the [published AArch64 dynamic entry][entry], not the
contents of a particular macOS installation. The app reservation here begins
at its main header. [KernelArgs validation](../guestargs/mp_entry.h) checks
the frame, including argc, pointers, vector ends and strings. Its new initial
entry variant allows word alignment; the existing mapped loader still
requires 16-byte alignment. Neither maps the app or authenticates a string.

The prefix and a complete target instruction must lie in file-backed
`__TEXT,__text`. After checking the whole prefix against the expected
operation and target, the mapped interpreter receives a single instruction
at a time. It must preserve the original SP in X0, round the working SP
down to 16 bytes, clear FP and LR, and take a direct, non-linking branch to
the pinned destination outside the prefix. Every other register and the
flags must preserve their initial values after each step. Only the initial
and final image-relative offsets survive. The test uses original thin and
FAT wrappers with forward and backward branches, both SP alignments and
four slides. It rejects every single-bit prefix change independently of
the identity check.

For this five-word operation only, X0–X28, FP, LR and NZCV come from the
same authorized [thread record][record], not sentinels. The metadata
reader only records the offset; it still reads no register other than PC.
Following XNU's [loader selection][selection], [integer state][state],
[entry][pc] and [dynamic stack][sp] boundaries, the proof uses the slid PC
and private frame SP instead of values copied blindly from the record.
It rejects nonzero thread-format flags and never uses guest registers as
host pointers. X1–X28 and NZCV at the branch must also agree with the
source bytes. The thin test uses zero-valued inputs; the FAT variant has
distinct 64-bit values, nonzero NZCV and a deliberately unusable file SP.

The target is **not fetched**. This models only integer inputs, not XNU's
entire execution state or permission to resume in C. The actual
[C startup][c-start], its inputs, clock, trace, self-rebase, dyld restart,
launchd and desktop remain unverified. No Apple guest bytes are used.

[entry]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L23-L90
[c-start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1357-L1382
[record]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/arm/_structs.h#L128-L138
[selection]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/mach_loader.c#L3268-L3278
[state]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm64/status.c#L118-L168
[pc]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_exec.c#L893-L917
[sp]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_exec.c#L1949-L1961
