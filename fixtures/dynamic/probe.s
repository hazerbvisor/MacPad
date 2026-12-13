// Each image has its own writable constructor count. A missing or repeated
// constructor cannot return the expected result.
.data
.p2align 3
Lcount:
    .quad 0
.ifdef MP_CHAINED
// LLD converts the constructor itself to an offset. Follow two adjacent
// rebased pointers so missing either fixup prevents initialization.
Lroot:
    .quad LcountPointer
LcountPointer:
    .quad Lcount
.endif

.text
.p2align 2
Linitialize:
.ifdef MP_CHAINED
    adrp x9, Lroot@PAGE
    add x9, x9, Lroot@PAGEOFF
    ldr x9, [x9]
    ldr x9, [x9]
.else
    adrp x9, Lcount@PAGE
    add x9, x9, Lcount@PAGEOFF
.endif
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
.ifdef MP_CHAINED
    mov w11, #34
    eor w11, w11, w10           // 34 XOR the verified constructor count = 35
    add w0, w0, w11
.else
    add w0, w0, #35
.endif
    ret
Lbad_init:
    mov w0, #65
    ret

.section __DATA,__mod_init_func,mod_init_funcs
.p2align 3
    .quad Linitialize
