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
.ifdef MP_CACHE_RESTART
    str x4, [sp, #8]              // launch timestamp (nonreturning variant)
.else
    str x30, [sp, #8]
.endif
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
.ifdef MP_CACHE_CONFIG
    // No more preads: reclaim an aligned page inside the two old buffers.
    // Consume the original main header before overwriting any of it.
    ldr x4, [x22, #224]
    ldp x5, x6, [x22, #496]
    cmp x6, #4, lsl #12
    b.ne failure
    add x4, x4, x5
    and x28, x23, #-16384
    mov x27, x28
    mov x26, #64
clear_page:
    .set chunk, 0
    .rept 16
    stp xzr, xzr, [x27, #chunk]
    .set chunk, chunk + 16
    .endr
    add x27, x27, #256
    sub x26, x26, #1
    cbnz x26, clear_page
    adr x7, Lconfig
    mov x8, x28
    mov x26, #7
copy_header:
    ldp x9, x10, [x7], #16
    stp x9, x10, [x8], #16
    sub x26, x26, #1
    cbnz x26, copy_header

    // Last descriptor {-1,1,0}; last mapping is private-memory copy-in.
    mov w7, #-1
    mov w8, #1
    stp w7, w8, [x20]
    str wzr, [x20, #8]
    movk x8, #1, lsl #32
    stp x4, x6, [x21]
    stp x28, xzr, [x21, #16]
    stp xzr, x8, [x21, #32]
    add x0, x0, #1
    add x2, x2, #1
.endif
    add x3, sp, #64
    mov x16, #536
    svc #0x80
    b.cs failure
    cbnz x0, failure

.ifdef MP_CACHE_CONFIG
    // Poison the source after success: reads must use a private snapshot.
    str xzr, [x28]
.endif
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
.ifdef MP_CACHE_CONFIG
    ldr x17, [x9, #496]
    add x17, x9, x17
    mov x8, x17
    adr x7, Lconfig
    mov x26, #7
check_header:
    ldp x4, x5, [x7], #16
    ldp x14, x15, [x8], #16
    cmp x4, x14
    b.ne failure
    cmp x5, x15
    b.ne failure
    sub x26, x26, #1
    cbnz x26, check_header
.endif
    ldr x12, [x9, #128]
    add x12, x12, x11
.ifdef MP_CACHE_RESTART
    // Find both LC_UUIDs, rather than assuming their command order.
    adrp x19, ___dso_handle@PAGE
    add x19, x19, ___dso_handle@PAGEOFF
    mov x0, x19
    bl LfindID
    cbz x0, failure
    ldp x26, x27, [x0]
    ldr x0, [x9, #120]
    add x0, x0, x11
    bl LfindID
    cbz x0, failure
    ldp x20, x21, [x0]
    cmp x20, x26
    b.ne failure
    cmp x21, x27
    b.ne failure

    // Original startup frame, disk header, cache base, entry and clock.
    add x0, sp, #1024
    add x0, x0, #8, lsl #12
    mov x1, x19
    mov x2, x9
    mov x3, x12
    ldr x4, [sp, #8]
    mov sp, x0
    br x3
.else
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
.endif  // MP_CACHE_RESTART
failure:
.ifdef MP_CACHE_RESTART
    mov x30, #0
.endif
    mov x0, #64
    add sp, sp, #1024
    add sp, sp, #8, lsl #12
    ret
.ifdef MP_CACHE_RESTART
LfindID:
    ldp w5, w6, [x0, #16]
    cbz w5, LnoID
    cmp w5, #16
    b.hi LnoID
    cmp w6, #992
    b.hi LnoID
    add x7, x0, #32
    mov x0, #0
Lcmd:
    cmp x6, #8
    b.lo LnoID
    ldp w13, w14, [x7]
    cmp x14, #8
    b.lo LnoID
    cmp x14, x6
    b.hi LnoID
    and x15, x14, #7
    cbnz x15, LnoID
    cmp w13, #0x1b
    b.ne Lcontinue
    cmp w14, #24
    b.ne LnoID
    cbnz x0, LnoID
    add x0, x7, #8
Lcontinue:
    add x7, x7, x14
    sub x6, x6, x14
    sub x5, x5, #1
    cbnz x5, Lcmd
    cbnz x6, LnoID
    ret
LnoID:
    mov x0, #0
    ret
.endif
.p2align 3
.ifdef MP_CACHE_CONFIG
Lconfig:
    .asciz "dyld_data    v3"
    .quad 0x4d50, 42               // synthetic filesystem and file IDs
    .long 0, 80                    // no alternate path; cache path after header
    .quad 0, 1, 0, 2, 0            // padding and 2 artificial 128-bit flags
    .asciz "/Examples/Caches/Cache64a"
    .p2align 3, 0
.endif
Lbasename:
    .asciz "Cache64a"
Ldirectory:
    .asciz "/Examples/Caches"
.ifdef MP_CACHE_LINK
.p2align 2
.endif
