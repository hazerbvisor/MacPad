# ARM64 guest SVC boundary

This is a **guest-only fixture ABI**. It does not implement XNU, Mach services
or host syscall forwarding. It is separate from the project's private
`guestcall` numbers, which overlap: select one ABI per guest on the host.

Pass the actual `MP_CPU_SVC` stop once to `mp_darwin_handle`, along with
the same stable guest fetch mapping and a checked guest read callback.
The decoder verifies `svc #0x80` at `cpu.pc - 4`. It reports that instruction
PC, the resume PC, raw X16 and the signed low 32-bit selector. Mach (negative),
platform (INT32_MIN), indirect (X16 zero), all unknown numbers, and encodings
with extra upper bits are never dispatched by this default handler. An
unsupported trap reports its selector and leaves CPU, output and process
state alone. Invalid state,
a stale/nonmatching instruction or a different stop changes nothing. Stop on
either error; the caller is responsible for stop provenance and task identity.

Only these direct BSD calls have effects:

* 20: getpid returns the **virtual** positive PID provided at initialization.
* 4: write accepts full X0 values 1 and 2 only. It copies X2 bytes from guest
  address X1 to separate 1 KiB binary stdout/stderr buffers. Writes are
  all-or-nothing; a zero count needs no read. Bad fd, bad address or full
  buffer return guest errors 9, 14 or 28, respectively.
* 1: exit records the low eight status bits and makes the guest terminal.
  No host process exits.

A resumed BSD call has the result or positive errno in X0, zero in X1 and
carry clear for success or set for failure. Other flags and PC are preserved.
This is stricter than XNU on selector aliases and not a full POSIX write.

### Explicit ARM64 thread-data option

A harness that has assigned each active guest thread a **distinct** two-slot
(or larger) mapped area can route its platform stop to `mp_darwin_handle_tsd`
**instead of** the default handler. Only exact X16 = `0x80000000` is serviced:

* X3 = 2 binds the CPU's virtual `TPIDRRO_EL0` to X0, which must equal this
  thread's assigned base or zero (clear). No general register changes.
* X3 = 3 reads the current base into X0, initially zero. Both operations
  preserve NZCV, the separate `TPIDR_EL0`, the guest streams and the PC.

This intentionally narrow policy rejects aliases, peer bases and unknown
operations. An invalid, unaligned or mismatched host assignment is a harness
error. The caller owns assignment, mapping and identity checks; do not derive
the assignment from the guest argument. This changes no memory permissions.
Guest loads and stores still use the checked CPU callbacks. The fixture does
not create threads, allocate pthread structures or modify a host register.
Existing boot routes do not opt in.

### Tests

Run `sh darwinabi/test.sh` for portable C checks. With Clang and LLVM LLD,
`sh darwinabi/test.sh --linked` also assembles and links our original
`probe.s`, maps the resulting ARM64 Mach-O with a slide, and interprets it
under a fixed budget. The probe checks virtual PID and carry, writes four
guest bytes and exits 42. A separate invocation reports Mach -28 and stops.
Two more contexts share this image and bind distinct virtual thread-data bases,
switch at each SVC and each recover a different 64-bit value via guest memory.
A negative case exercises the same store without a writable mapping.

Public ABI references (no Apple binaries or SDK required):

* [ARM64 trap register](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/arm/syscall_sw.h)
  and [SVC classification](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/arm64/sleh.c).
* [BSD call numbers](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/syscalls.master),
  [return conventions](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/dev/arm/systemcalls.c)
  and [guest errno values](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/errno.h).
* [ARM64 thread-base startup call](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/libsyscall/custom/custom.s#L135-L143)
  and [platform cases 2 and 3](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/arm64/machine_routines.c#L2554-L2579).
