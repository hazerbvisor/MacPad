// The linker records _main in LC_MAIN. This is a test input for a guest
// interpreter, not a host executable or a simulated dyld entry point.
.text
.p2align 2
.globl _main
_main:
    cmp w0, #2
    b.ne Lbad_args
    ldr x9, [x1, #16]           // argv[argc] must be NULL
    cbnz x9, Lbad_args
    ldr x9, [x1, #8]
    cbz x9, Lbad_args
    ldrb w0, [x9]
    cmp w0, #55                 // '7'
    b.ne Lbad_args
    ldrb w10, [x9, #1]
    cbnz w10, Lbad_args
    sub w0, w0, #48             // '7' -> 7

    sub sp, sp, #16
    str x30, [sp, #8]
    adrp x9, _mp_accumulate@GOTPAGE
    ldr x9, [x9, _mp_accumulate@GOTPAGEOFF]
    blr x9
    ldr x30, [sp, #8]
    add sp, sp, #16
    ret
Lbad_args:
    mov w0, #64
    ret
