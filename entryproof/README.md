# Isolated entry-instruction proof

Run `sh entryproof/test.sh`. The only issuer in this repository is private to
the test. It uses a self-authored sparse byte vector, **not a Mach-O or a
system file**. There is no filename argument, device hook or default issuer.

`mp_entryproof_check` requires [bootplan](../bootplan) to validate the numeric
mapping at a nonzero slide before invoking a mandatory trusted issuer. The
issuer must independently authenticate and authorize the exact immutable
slice, match its metadata and cache to the manifest, and supply four bytes
at the checked slice-relative entry. The plan compares **provided** hashes;
it does not compute or attest them. A metadata report, a UUID alone or a
digest copied from the observed file cannot provide that trust.

The private retirement check accepts only the SP-to-X0 move predicted by
[Apple's published ARM64 entry](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L85-L90).
The interpreter fetches the issuer's word once, without data access, service
dispatch, JIT or continuation. The check requires a one-instruction budget
stop, PC advanced by four, X0 changed to the initial SP, and every other
register unchanged. Other first instructions, including authentication
instructions, fail **before** interpretation. Only relative offsets survive
success. This is not proof of stack construction, self-rebase or boot.

## Why the observed macOS profile cannot pass

The [25G342 host inventory](https://github.com/hazerbvisor/MacPad/actions/runs/49176876951/job/151280328549)
was metadata only. Current plan policy rejects raw subtype `0x80000002`,
header flag `MH_TWOLEVEL` and the `SG_NORELOC` segment independently. It
cannot represent all format-12 chain requirements. Do not remove those
fields, cast ARM64e to ARM64, or feed a system image to the test.

A future **one-word-only** route needs a trusted local verifier and its own
exact profile policy, not broader full-process privileges. Authenticate the
selected FAT slice, OS build and cache set against independent pins; check
the seven segments, commands, permissions, 16 KiB layout and USERLAND24
metadata without rewriting pointers. Verify the entire aligned thread entry
lies in file-backed RX code. For this observation the entry offset is
`0x49c0` **within the slice**; derive it again, check all additions, and
apply the FAT offset only to the file read and the guest slide only to PC.
Check for mapping collisions and preserve the original bytes. Only then
could an authorized owner issue the word to the isolated check. Neither a
real verifier nor that ARM64e route is present. Supporting later instructions
and authenticated relocations is a separate, still-unmet requirement.
