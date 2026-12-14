// Original in-memory guest. No Apple images or host I/O.
// Preserve both copied pages, plus 16 bytes for a name built in guest memory.
.text
.p2align 2
.ifdef MP_FILES
.private_extern _mp_cache_probe
_mp_cache_probe:
.endif
    sub sp, sp, #8, lsl #12
    sub sp, sp, #16
    add x21, sp, #16
    add x22, x21, #4, lsl #12

// A linked loader caller already observed the miss.
.ifndef MP_FILES
    mov x0, x21
    mov x16, #294
    svc #0x80
    b.cc Lfail
    cmp x0, #12
    b.ne Lfail

.endif
    adr x0, Ldirectory
    mov x1, #0
    mov x2, #0
    mov x16, #5
    svc #0x80
    b.cs Lfail
    mov x19, x0

    mov x0, x19
    adr x1, Lmain_name
    mov x2, #0
    mov x3, #0
    mov x16, #463
    svc #0x80
    b.cs Lfail
    mov x20, x0

    mov x1, x21
    mov x2, #0x4000
    mov x3, #0
    mov x16, #153
    svc #0x80
    b.cs Lfail
    cmp x0, #4, lsl #12
    b.ne Lfail
    mov x0, x20
    mov x16, #6
    svc #0x80
    b.cs Lfail

    // Require one split member at +640. Append its supplied suffix (up to
    // seven bytes and NUL) to the eight-byte name; the host never picks it.
    ldr w8, [x21, #392]
    cmp w8, #640
    b.ne Lfail
    ldr w8, [x21, #396]
    cmp w8, #1
    b.ne Lfail
    adr x9, Lmain_name
    ldr x9, [x9]
    ldr x8, [x21, #664]
    lsr x10, x8, #56
    cbnz x10, Lfail
    stp x9, x8, [sp]

    mov x0, x19
    mov x1, sp
    mov x2, #0
    mov x3, #0
    mov x16, #464
    svc #0x80
    b.cs Lfail
    mov x20, x0

    mov x1, x22
    mov x2, #0x4000
    mov x3, #0
    mov x16, #414
    svc #0x80
    b.cs Lfail
    cmp x0, #4, lsl #12
    b.ne Lfail
    mov x0, x20
    mov x16, #399
    svc #0x80
    b.cs Lfail
    mov x0, x19
    mov x16, #6
    svc #0x80
    b.cs Lfail

    // Compare all 16 child UUID bytes with the parent record.
    add x8, x21, #640
    ldp x9, x10, [x8]
    ldp x11, x12, [x22, #88]
    cmp x9, x11
    b.ne Lfail
    cmp x10, x12
    b.ne Lfail
    mov x0, #42
    b Ldone
Lfail:
    mov x0, #64
Ldone:
    add sp, sp, #16
    add sp, sp, #8, lsl #12
    ret
.p2align 3
Lmain_name:
    .asciz "Cache64e"
Ldirectory:
    .asciz "/Examples/Caches"
.ifdef MP_FILES
.p2align 2
.endif
