// Original guest fixture. No imports, host helper calls or system images.
.text
.p2align 2
.global _mp_startup_tick
_mp_startup_tick:
    mov x16, #179
    movz w0, #0x1234
    movk w0, #0x1f00, lsl #16
    svc #0x80
    cbnz x0, Lbad

    mov x16, #-89
    add x0, sp, #0
    svc #0x80
    cbnz x0, Lbad
    ldr w4, [sp]
    ldr w5, [sp, #4]
    sub w4, w4, #1
    sub w5, w5, #1
    cbnz w4, Lbad
    cbnz w5, Lbad

    mov x16, #116
    mov x0, #0
    mov x1, #0
    add x2, sp, #8
    svc #0x80
    cbnz x0, Lbad
    ldr x6, [sp, #8]
    svc #0x80
    cbnz x0, Lbad
    ldr x7, [sp, #8]
    sub x0, x7, x6
    ret
Lbad:
    mov w0, #64
    ret

// Only the normal query, not the unmap or end-of-linking control requests.
// Return the original guest canary only on the expected empty-region error.
.global _mp_empty_region
_mp_empty_region:
    mov x16, #294
    mov x0, sp
    svc #0x80
    b.cc Lbad
    sub w1, w0, #12
    cbnz w1, Lbad
    ldr x0, [sp]
    ret
