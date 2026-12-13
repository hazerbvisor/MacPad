// Original guest-only ARM64 code. No libc, SDK, host launch or native traps.
// X5 selects the diagnostic path. The harness supplies virtual PID 73.
.text
.p2align 2
.globl _main
_main:
    cbnz x5, Lmach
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
