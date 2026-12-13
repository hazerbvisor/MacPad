// One checked, untagged, terminal DYLD_CHAINED_PTR_64 in __DATA_CONST.
// Derive all guest VAs from PC-relative references in the linked code.
.section __DATA_CONST,__const
.p2align 3
Lslot:
    .quad Lmarker

.data
.p2align 3
Lmarker:
    .long 42
    .long 0x41544144

.text
.p2align 10
.globl _mp_rebase
_mp_rebase:
    adrp x9, ___dso_handle@PAGE
    add x9, x9, ___dso_handle@PAGEOFF
    cbz x9, Lbad                // preferred VM is zero; require a slide
    movz x10, #4095
    and x10, x9, x10
    cbnz x10, Lbad

    adrp x11, Lslot@PAGE
    add x11, x11, Lslot@PAGEOFF
    adrp x13, Lmarker@PAGE
    add x13, x13, Lmarker@PAGEOFF

    // The entire raw word must be the unslid target, with no high bits,
    // binds, next hop or pre-applied slide. No other fixups are supported.
    ldr x12, [x11]
    sub x10, x13, x9
    sub x10, x12, x10
    cbnz x10, Lbad
    add x12, x9, x12
    ldr w10, [x12]
    cmp w10, #42
    b.ne Lbad

    str x12, [x11]
    ldr x14, [x11]
    sub x10, x14, x12
    cbnz x10, Lbad
    ldr w0, [x14]
    ret
Lbad:
    movz w0, #64
    ret
