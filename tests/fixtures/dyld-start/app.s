// Original ARM64 LC_MAIN guest. No imports, host calls or link-time fixups.
// Its only output is one byte from the argv supplied to the first loader.
.text
.p2align 2
.globl _mp_app
_mp_app:
    sub x9, x0, #2
    cbnz x9, Lbad
    add x9, sp, #16
    sub x9, x1, x9
    cbnz x9, Lbad
    add x9, sp, #40
    sub x9, x2, x9
    cbnz x9, Lbad
    add x9, sp, #56
    sub x9, x3, x9
    cbnz x9, Lbad
    ldr x1, [x1, #8]
    ldrh w9, [x1]
    sub w9, w9, #0x37
    cbnz w9, Lbad

    // write(1, argv[1], 1). Set carry before the trap: a successful
    // virtual write must both clear it and return the exact byte count.
    movz x16, #4
    movz x0, #1
    movz x2, #1
    cmp x0, #1
    svc #0x80
    b.cs Lbad
    sub x9, x0, #1
    cbnz x9, Lbad
    movz x0, #42
    b Lexit
Lbad:
    movz x0, #65
Lexit:
    movz x16, #1
    svc #0x80
