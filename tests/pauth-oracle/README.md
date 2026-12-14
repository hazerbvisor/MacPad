# Optional QEMU pointer-authentication differential

Run `sh tests/pauth-oracle/test.sh` from the checkout. Requires Python 3,
Clang with the AArch64 bare-metal target, LLD, and **system** QEMU with
`max,pauth-qarma5=on`. Override `CLANG` or `QEMU_SYSTEM_AARCH64` for
nonstandard paths. Verified with Clang/LLD 21 and QEMU 10.0.13 on Linux.

This compiles a tiny freestanding **test** ELF, not a macOS loader. QEMU
TCG emulates a private AArch64 virt machine with no firmware, disk,
network, semihosting, or access to host signing keys. Its emulated EL1
uses a 48-bit VA range, TBI off, IA enabled and deterministic public
test keys. Using a system emulator, rather than Linux user mode, keeps
the test keys and address profile under explicit fixture control.

* The first two vectors pin the [guestauth](../../guestauth/README.md)
  base and slide. Four more pin the two authenticated words at both
  [seven-segment guest slides](../selfrebase7/vectors.h).
  Extremal aligned addresses and reproducible generated
  cases exercise both key halves, slots, targets and diversity values.
* Each software result must exactly equal an independent QEMU `PACIA`
  result, survive QEMU `AUTIA`, and pass the software verifier.
  Addresses are integers only, never dereferenced or called.
* The software verifier must reject one bit flip per case, cycling all
  64 positions, and three fixed wrong-context cases. These are finite
  samples, not a claim that truncated signatures cannot collide. Invalid
  words do not enter `AUTIA`; the test does not model fault delivery.
* A wrong algorithm, missing PAuth, timeout, or unexpected serial output
  fails the test. There is no fallback to a dummy signature.

This validates one synthetic guest profile. It does not establish Apple
device behavior, host JIT availability, or a macOS boot.

References: [Arm's architecture guide](https://developer.arm.com/-/media/Arm%20Developer%20Community/PDF/Learn%20the%20Architecture/Providing%20protection%20for%20complex%20software.pdf),
[QEMU CPU features](https://www.qemu.org/docs/master/system/arm/cpu-features.html),
[QEMU virt](https://www.qemu.org/docs/master/system/arm/virt.html),
[QEMU's implementation](https://github.com/qemu/qemu/blob/v10.0.0/target/arm/tcg/pauth_helper.c).
