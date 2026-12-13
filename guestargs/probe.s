// MacPad's private SP-only first-loader probe. No imported symbols or services.
.text
.p2align 2
.globl _mp_guestargs
_mp_guestargs:
    ldr x9, [sp]
    movz x10, #1, lsl #32
    sub x11, x9, x10
    cbnz x11, Lbad
    ldr w11, [x9]
    movz w10, #0xfacf
    movk w10, #0xfeed, lsl #16
    sub w11, w11, w10
    cbnz w11, Lbad

    ldr x9, [sp, #8]
    sub x9, x9, #2
    cbnz x9, Lbad
    ldp x9, x10, [sp, #16]
    add x11, sp, #56
    sub x11, x9, x11
    cbnz x11, Lbad
    add x11, sp, #65
    sub x11, x10, x11
    cbnz x11, Lbad
    ldp x11, x12, [sp, #32]
    cbnz x11, Lbad
    cbnz x12, Lbad
    ldr x11, [sp, #48]
    cbnz x11, Lbad

    // The exact two strings: "mp-probe\0" and "7\0".
    ldr x11, [x9]
    movz x12, #0x706d
    movk x12, #0x702d, lsl #16
    movk x12, #0x6f72, lsl #32
    movk x12, #0x6562, lsl #48
    sub x11, x11, x12
    cbnz x11, Lbad
    ldrb w11, [x9, #8]
    cbnz w11, Lbad
    ldrh w11, [x10]
    sub w11, w11, #55
    cbnz w11, Lbad
.ifdef MP_HANDOFF
    b Lhandoff
    nop                         // Preserve every earlier branch displacement.
.else
    movz w0, #42
    ret
.endif
Lbad:
    movz w0, #64
    ret

.ifdef MP_HANDOFF
Lhandoff:
    // Fixed, read-only guest descriptor: version, header, constructor, entry.
    // Host validates sealed targets and all mappings before starting the task.
    movz x14, #3, lsl #32
    ldp x11, x12, [x14]
    sub x11, x11, #1
    cbnz x11, Lbad
    ldr x9, [sp]
    sub x12, x12, x9
    cbnz x12, Lbad
    ldp x13, x14, [x14, #16]
    cbz x13, Lbad
    cbz x14, Lbad
    stp x14, x30, [sp, #-16]!
    blr x13
    ldp x14, x30, [sp], #16
    ldr x0, [sp, #8]
    add x1, sp, #16
    add x2, sp, #40
    add x3, sp, #48
    br x14
.endif
