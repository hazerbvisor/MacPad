// Each image has its own writable constructor count. A missing or repeated
// constructor cannot return the expected result.
.data
.p2align 3
Lcount:
    .quad 0

.text
.p2align 2
Linitialize:
    adrp x9, Lcount@PAGE
    add x9, x9, Lcount@PAGEOFF
    ldr x10, [x9]
    add x10, x10, #1
    str x10, [x9]
    ret

.globl _mp_accumulate
_mp_accumulate:
    adrp x9, Lcount@PAGE
    ldr x10, [x9, Lcount@PAGEOFF]
    cmp x10, #1
    b.ne Lbad_init
    add w0, w0, #35
    ret
Lbad_init:
    mov w0, #65
    ret

.section __DATA,__mod_init_func,mod_init_funcs
.p2align 3
    .quad Linitialize
