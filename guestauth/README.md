# Synthetic guest instruction-pointer authentication

Run `sh guestauth/test.sh` from the checkout root. This C11 reference model
requires no host PAC support. It operates on integers, never host addresses,
and it does not load or execute an image. For an independent, optional
QEMU comparison with guest PACIA/AUTIA, run `sh tests/pauth-oracle/test.sh`.

The profile is deliberately narrow. Its QARMA-64-5 (σ₂) guest IA key is
supplied explicitly, not read from any CPU. All-zero configuration is
rejected. Addresses must be untagged lower-range guest VAs below 2^48,
with a nonzero 4-byte-aligned instruction target and a nonzero 8-byte-aligned
storage slot. Only key 0 (IA) with address diversity set is accepted.
The slot VA occupies the low 48 bits of the modifier, the diversity constant
its high 16 bits. With TBI off, bit 55 remains the lower-range selector;
bits 63:56 and 54:48 carry the 15 signature bits.

The caller must independently validate the mapped target, slot permissions,
slide arithmetic and relocation metadata. Verification compares **all 64 bits**
against the signed expected target from that validated record. It never
returns a pointer extracted from the untrusted word. This is a checked
fixture predicate, not an implementation of architectural exception,
branch or return behavior. There is no fallback for unknown profiles.

The tests use public synthetic keys. They check the published full-width
known-answer vector, two resolved address pairs, all one-bit corruptions
of each signed word, altered context and invalid inputs. For the virtual
image at 0x100000000, target offset 0x1000, slot offset 0x4000, diversity
0x1234, and key (Hi, Lo) = (0x0123456789abcdef, 0x0fedcba987654321):

| Slide | Expected signed word |
| --- | --- |
| 0 | 0x5b38000100001000 |
| 0x200000 | 0x4a3c000100201000 |

This tests a guest profile, not the configuration of Apple hardware. A
short signature can collide; the wrong-context tests check these specific
vectors, not collision resistance. The model is not constant time, does
not manage secrets, and must not be used to protect host operations or
authorize real images. No host authorization or loader policy is changed.

References: [Arm A64 pointer authentication pseudocode](https://support.arm.com/documentation/111108/2026-03/Shared-Pseudocode/aarch64-functions-pac)
(ComputePAC and AddPAC), [Clang arm64e pointer authentication](https://clang.llvm.org/docs/PointerAuthentication.html)
(discriminator blending), and [Avanzi's QARMA paper](https://eprint.iacr.org/2016/444)
(appendix A.1, QARMA64_5, σ₂).
