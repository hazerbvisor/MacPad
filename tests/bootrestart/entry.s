// Original ARM64 cache entry, no externals. This code does not return to
// the disk image. Use only the five restart arguments, not saved scratch.
.text
.p2align 2
Lstart:
    mov x29, #0
    mov x30, #0
    mov x5, sp
    cmp x5, x0
    b.ne Lbad
    cbz x1, Lbad
    cbz x4, Lbad
    adr x5, Lstart
    ldr x6, [x2, #224]
    sub x7, x2, x6
    ldr x8, [x2, #128]
    add x8, x8, x7
    cmp x8, x3
    b.ne Lbad
    cmp x5, x3
    b.ne Lbad
    // Check the dynamic page the disk guest constructed and discarded.
    ldr x10, [x2, #496]
    add x10, x10, x2
    ldr x11, [x10, #24]
    cmp x11, #42
    b.ne Lbad
    // Follow the cross-member image index before entering the app.
    ldr w12, [x2, #448]
    add x12, x12, x2
    ldr x13, [x12]
    add x13, x13, x7
    ldr w14, [x13, #12]
    cmp w14, #6
    b.ne Lbad
    ldrb w14, [x13, #112]
    cmp w14, #5
    b.ne Lbad
    b Lscan

// Reuse the same bounded app command scanner as our disk-only test.
.set MP_CACHE_ENTRY, 1
.set MP_TRANSFER, 1
.set MP_COMBINED, 1
.include "tests/fixtures/dyld-start/start.s"
