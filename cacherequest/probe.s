// One original guest request sequence. 1024 bytes for result, request,
// and scratch filename, then two 16 KiB pages retained on the guest stack.
.text
.p2align 2
.ifdef MP_CACHE_LINK
.private_extern _mp_cache_probe
_mp_cache_probe:
.endif
    sub sp, sp, #8, lsl #12
    sub sp, sp, #1024
.ifdef MP_CACHE_LINK
    // Caller already observed the miss and verified no copyout.
    str x30, [sp, #8]
.else
    mov x0, sp
    mov x16, #294
    svc #0x80
    b.cc failure
    cmp x0, #12
    b.ne failure
.endif

    adr x0, Ldirectory
    mov x1, #0
    mov x2, #0
    mov x16, #5
    svc #0x80
    b.cs failure
    mov x19, x0                 // directory
    add x20, sp, #16            // 3 x 12 bytes of file records
    add x21, sp, #64            // 7 x 48 bytes of mapping records
    add x22, sp, #1024          // main header
    mov x23, x22                // current page
    mov x24, #0                 // total maps
    mov x25, #0                 // file index
    mov x26, #0                 // next split record
    adr x1, Lbasename
next_file:
    mov x0, x19
    mov x2, #0
    mov x3, #0
    mov x16, #463
    svc #0x80
    b.cs failure
    str w0, [x20]
    mov x1, x23
    mov x2, #0x4000
    mov x3, #0
    mov x16, #153
    svc #0x80
    b.cs failure
    cmp x0, #4, lsl #12
    b.ne failure

    cbnz x25, compare_child
    ldr w7, [x22, #396]
    cmp w7, #2
    b.ne failure
    ldr w26, [x22, #392]
    cmp x26, #1024
    b.hi failure
    add x26, x26, x22
    ldr w7, [x22, #240]         // max slide only on main
    str w7, [x20, #8]
    b mappings
compare_child:
    ldp x9, x10, [x26]
    ldp x11, x12, [x23, #88]
    cmp x9, x11
    b.ne failure
    cmp x10, x12
    b.ne failure
    add x26, x26, #56
    str wzr, [x20, #8]
mappings:
    ldp w27, w28, [x23, #16]
    cmp w27, #552
    b.ne failure
    cbz w28, failure
    add x24, x24, x28
    cmp x24, #7
    b.hi failure
    str w28, [x20, #4]
    add x20, x20, #12
    add x27, x27, x23
next_row:
    ldp x4, x5, [x27]
    ldp x6, x7, [x27, #16]
    stp x4, x5, [x21]
    stp x6, xzr, [x21, #16]    // file offset and zero slide-info size
    stp xzr, x7, [x21, #32]    // zero slide-info address, both permissions
    add x21, x21, #48
    add x27, x27, #32
    sub x28, x28, #1
    cbnz x28, next_row

    add x25, x25, #1
    cmp x25, #3
    b.eq request
    add x23, x22, #4, lsl #12
    adr x9, Lbasename
    ldr x9, [x9]
    ldr x10, [x26, #24]
    lsr x11, x10, #56
    cbnz x11, failure
    add x1, sp, #432
    stp x9, x10, [x1]          // append the suffix from this split record
    b next_file
request:
    cmp x24, #7
    b.ne failure
    mov x0, x25
    add x1, sp, #16
    mov x2, x24
    add x3, sp, #64
    mov x16, #536
    svc #0x80
    b.cs failure
    cbnz x0, failure

    add x20, sp, #16
close_member:
    ldr w0, [x20]
    mov x16, #6
    svc #0x80
    b.cs failure
    add x20, x20, #12
    sub x25, x25, #1
    cbnz x25, close_member
    mov x0, x19
    mov x16, #6
    svc #0x80
    b.cs failure

    // Obtain the slid start only through the new shared-region query.
    mov x16, #294
    mov x0, sp
    svc #0x80
    b.cs failure
    cbnz x0, failure
    ldr x9, [sp]
    ldr x10, [x9, #224]
    sub x11, x9, x10
    ldr x12, [x9, #128]
    add x12, x12, x11
.ifdef MP_CACHE_LINK
    blr x12                     // linked fixture: return to finish the loader
    ldr x30, [sp, #8]
    add sp, sp, #1024
    add sp, sp, #8, lsl #12
    ret
.else
    add sp, sp, #1024
    add sp, sp, #8, lsl #12
    br x12                       // cachemap/probe.s: restart
.endif
failure:
    mov x0, #64
    add sp, sp, #1024
    add sp, sp, #8, lsl #12
    ret
.p2align 3
Lbasename:
    .asciz "Cache64a"
Ldirectory:
    .asciz "/Examples/Caches"
.ifdef MP_CACHE_LINK
.p2align 2
.endif
