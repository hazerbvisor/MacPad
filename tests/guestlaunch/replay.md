# Replay the guest startup fixture offline

Run `sh tests/guestlaunch/replay.sh --require` on an arm64 Mac or Linux host.
With no flag, other hosts check capture and generation but skip ARM64 execution.
For an ARM64 cross-compiler with a static C library and user-mode QEMU:

```sh
AARCH64_CC=aarch64-linux-gnu-gcc QEMU=qemu-aarch64 sh tests/guestlaunch/replay.sh --qemu
```

The adapter redirects only the [fixture](main.c)'s entry and mapped CPU
call at compile time. It does not duplicate the scenario or replace service
handlers. First the interpreter records arithmetic keys. The [generator](../../jitreplay/generate.c)
translates each distinct key into a leaf for a normal, statically bound test
binary. Files stay in a temporary directory.

For every CPU slice the adapter copies the incoming register bank and bounded
guest memory. It runs the reference interpreter on that copy and compares
stop reason, registers, PC, flags, guest thread pointer and all mapped bytes
against the tested path. This includes the PC immediately after each SVC.
The scheduler handles that request **once**. When the task resumes, its
service results are inputs to both executions of the next slice.

The original assertions still require the checked pixel, a recorded failure
without a frame for bad inputs, and stale-port rejection. Any declined
translation fails replay even if the interpreter would recover: a second
build deliberately omits a key to verify this. Only a full replay prints the
offline ARM64 pass. None of these checks enable live JIT, launch Apple's
services or measure iPad performance.
