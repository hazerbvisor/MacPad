// Original, bounded by the interpreter. The guest does the retry and sum.
.text
    movz x9, #0xc000
    movk x9, #0xffff, lsl #16
    movk x9, #0xf, lsl #32
    ldrb w10, [x9, #0x91]
    cbnz w10, hardware
sample:
    ldr x11, [x9, #0x98]
    ldrb w10, [x9, #0x90]
    cbnz w10, hardware
    mov w16, #-3
    svc #0x80
    ldr x12, [x9, #0x98]
    eor x13, x11, x12
    cbnz x13, sample
    add x0, x0, x11
    ret
hardware:
    mrs x0, cntvct_el0
    ret
// Negative fixtures: no stores to these fields, no reads from adjacent slots.
    str x0, [x9, #0x98]
    ldr x0, [x9, #0x88]
