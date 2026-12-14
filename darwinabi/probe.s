// Original guest-only ARM64 code. No libc, SDK, host launch or native traps.
// X5 selects the diagnostic path. The harness supplies virtual PID 73.
.text
.p2align 2
.globl _main
_main:
    cbnz x5, Ldiagnostic
    mov x16, #20
    svc #0x80
    b.cs Lfail
    sub x0, x0, #73
    cbnz x0, Lfail
    mov x16, #4
    mov x0, #1
    adr x1, Lbytes
    mov x2, #4
    svc #0x80
    b.cs Lfail
    sub x0, x0, #4
    cbnz x0, Lfail
    mov x0, #42
Lexit:
    mov x16, #1
    svc #0x80
Lfail:
    mov x0, #64
    b Lexit
Lmach:
    mov x16, #-28
    svc #0x80
    b Lfail
Lbytes:
    .ascii "ok!"
    .byte 10

Ldiagnostic:
    tbnz x5, #0, Lmach
    // X5=2: set a virtual thread base from X0, then discard the address.
    mov x3, #2
    mov x16, #0x80000000
    svc #0x80
    mrs x2, TPIDRRO_EL0
    str x1, [x2, #8]
    mov x2, #0
    mov x0, #0
    mov x3, #3
    svc #0x80
    mrs x2, TPIDRRO_EL0
    ldr x0, [x0, #8]
    ret

.data
.p2align 4
    .quad 0, 0, 0, 0 // Two independent pairs of guest slots.
