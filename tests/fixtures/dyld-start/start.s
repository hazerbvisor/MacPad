// A private first-entry probe, not an implementation of Apple's dyld.
// Read the caller's guest stack, not LC_MAIN argument registers. Use only
// bounded reads of the expected strings, including the last NUL of each.
.text
.p2align 10
.globl _mp_start
_mp_start:
    ldp x9, x10, [sp]
    cbz x9, Lbad
    sub x10, x10, #2
    cbnz x10, Lbad
    ldr w11, [x9]
    movz w12, #0xfacf
    movk w12, #0xfeed, lsl #16
    sub w11, w11, w12
    cbnz w11, Lbad

    ldp x9, x10, [sp, #16]  // argv[0], argv[1]
    ldp x11, x13, [sp, #32] // NULL, envp[0]
    cbnz x11, Lbad
    ldp x11, x14, [sp, #48] // NULL, apple[0]
    cbnz x11, Lbad
    ldr x11, [sp, #64]      // NULL
    cbnz x11, Lbad
    cbz x9, Lbad
    cbz x10, Lbad
    cbz x13, Lbad
    cbz x14, Lbad

.macro check8 base,off,a,b,c,d
    ldr x11, [\base, #\off]
    movz x12, #\a
    movk x12, #\b, lsl #16
    movk x12, #\c, lsl #32
    movk x12, #\d, lsl #48
    sub x11, x11, x12
    cbnz x11, Lbad
.endm

    // "mp-probe\0", "7\0"
    check8 x9, 0, 0x706d, 0x702d, 0x6f72, 0x6562
    ldrb w11, [x9, #8]
    cbnz w11, Lbad
    ldrh w11, [x10]
    sub w11, w11, #0x37
    cbnz w11, Lbad

    // "MACPAD_PROBE=1\0" (15 bytes)
    check8 x13, 0, 0x414d, 0x5043, 0x4441, 0x505f
    ldr w11, [x13, #8]
    movz w12, #0x4f52
    movk w12, #0x4542, lsl #16
    sub w11, w11, w12
    cbnz w11, Lbad
    ldrh w11, [x13, #12]
    movz w12, #0x313d
    sub w11, w11, w12
    cbnz w11, Lbad
    ldrb w11, [x13, #14]
    cbnz w11, Lbad

    // "executable_path=/mp-probe\0" (26 bytes)
    check8 x14, 0,  0x7865, 0x6365, 0x7475, 0x6261
    check8 x14, 8,  0x656c, 0x705f, 0x7461, 0x3d68
    check8 x14, 16, 0x6d2f, 0x2d70, 0x7270, 0x626f
    ldrh w11, [x14, #24]
    sub w11, w11, #0x65
    cbnz w11, Lbad

    movz w0, #42
    ret
Lbad:
    movz w0, #64
    ret
