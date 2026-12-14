// Import-free original LC_MAIN. Do not rely on private loader registers.
// Query the retained view twice, separated by a rejected query copyout.
.text
.p2align 2
.globl _mp_view
_mp_view:
    sub sp, sp, #16
    mov x0, sp
    mov x16, #294
    svc #0x80
    b.cs Lbad
    cbnz x0, Lbad
    ldr x19, [sp]
    cbz x19, Lbad
    ldr x9, [x19, #224]
    sub x20, x19, x9             // slide
    ldr x21, [x19, #496]
    add x21, x21, x19            // dynamic data (region-relative)
    ldr x9, [x21, #24]
    cmp x9, #42
    b.ne Lbad
    ldr x9, [x19, #120]
    ldr x25, [x19, #128]
    sub x9, x25, x9
    cmp x9, #256
    b.ne Lbad
    add x25, x25, x20           // mapped cache entry (not callable here)

    // The name index, path trie, and LC_ID_DYLIB must agree byte for byte.
    ldr w9, [x19, #448]
    ldr w10, [x19, #452]
    cmp w10, #1
    b.ne Lbad
    add x9, x19, x9
    ldr x22, [x9]
    add x22, x22, x20
    ldr w24, [x9, #24]
    add x24, x24, x19
    ldr w9, [x22, #12]
    cmp w9, #6
    b.ne Lbad
    ldrb w9, [x22, #112]
    cmp w9, #5
    b.ne Lbad
    ldr w9, [x22, #128]
    cmp w9, #13
    b.ne Lbad
    ldr w9, [x22, #136]
    cmp w9, #24
    b.ne Lbad
    add x22, x22, #152
    ldp x23, x9, [x19, #264]
    cmp x9, #25
    b.ne Lbad
    add x23, x23, x20
    ldrh w9, [x23]
    cmp w9, #256
    b.ne Lbad
    ldr w9, [x23, #20]
    movz w10, #0x1600
    movk w10, #1, lsl #16
    cmp w9, w10
    b.ne Lbad
    ldrb w9, [x23, #24]
    cbnz w9, Lbad
    add x23, x23, #2
    adr x10, Lname
    mov x9, #0
Lloop:
    add x15, x10, x9
    ldrb w11, [x15]
    add x15, x22, x9
    ldrb w12, [x15]
    add x15, x23, x9
    ldrb w13, [x15]
    add x15, x24, x9
    ldrb w14, [x15]
    cmp w11, w12
    b.ne Lbad
    cmp w11, w13
    b.ne Lbad
    cmp w11, w14
    b.ne Lbad
    add x9, x9, #1
    cmp x9, #19
    b.lo Lloop

    mov x0, x21                  // query cannot overwrite verified metadata
    mov x16, #294
    svc #0x80
    b.cc Lbad
    cmp x0, #14
    b.ne Lbad
    ldr x9, [x21]
    movz x10, #0x7964
    movk x10, #0x646c, lsl #16
    movk x10, #0x645f, lsl #32
    movk x10, #0x7461, lsl #48
    cmp x9, x10
    b.ne Lbad
    add x0, sp, #8
    mov x16, #294
    svc #0x80
    b.cs Lbad
    cbnz x0, Lbad
    ldr x9, [sp, #8]
    cmp x9, x19
    b.ne Lbad
    mov x0, #1
    mov x1, x22                 // copied from the retained library, not Lname
    mov x2, #18
    mov x16, #4
    svc #0x80
    b.cs Lbad
    cmp x0, #18
    b.ne Lbad
    ldr x0, [x21, #24]          // use the retained config's test file ID
    b Lexit
Lbad:
    mov x0, #65
Lexit:
    add sp, sp, #16
    mov x16, #1
    svc #0x80
Lname:
    .asciz "/mp/libProbe.dylib"
.p2align 2
