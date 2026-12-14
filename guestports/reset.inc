// Reset a registered service without leaking a name, packet or grant to
// the next service. X26 is the current member of X24; X21 is detached.
Lreset:
    mov x29, x30
    mov w22, #16                  // more resets than simultaneous slots
Lagain:
    mov x0, x20
    mov x1, x26
    mov x2, x26
    mov w3, #19                   // COPY_SEND -> two local references
    mov x16, #-21
    svc #0x80
    cbnz x0, Lbad
    mov x0, x20
    mov x16, #-18                 // release one, retain the ability to send
    svc #0x80
    cbnz x0, Lbad
    mov x3, x26
    bl Lpost                      // deliberately leave a packet queued

    mov x0, x20
    mov x1, x26
    mov w2, #1                    // MACH_PORT_RIGHT_RECEIVE
    mov w3, #-1
    mov x16, #-19                 // close receive -> one dead-name reference
    svc #0x80
    cbnz x0, Lbad
    mov x0, x20
    mov x16, #-18
    svc #0x80
    cbnz x0, Lbad
    mov x19, x26
    mov w1, #1
    bl Lnew
    mov x26, x0
    cmp x26, x19
    b.eq Lbad
    mov x0, x20
    mov x1, x26
    mov x2, x26
    mov w3, #20
    mov x16, #-21
    svc #0x80
    cbnz x0, Lbad

    mov x1, x26
    mov x2, x24
    bl Lmove
    mov x27, xzr
    mov x5, x24
    bl Ltake                      // no queued bytes survive replacement
    add x0, sp, #16
    lsl x5, x19, #32             // old receive name is also retired
    svc #0x80
    movz w9, #0x4002
    movk w9, #0x1000, lsl #16
    cmp w0, w9                    // MACH_RCV_INVALID_NAME
    b.ne Lbad
    mov x3, x26
    bl Lpost
    mov x3, x19
    str x3, [sp, #24]             // readdress the same request to the stale name
    add x0, sp, #16
    svc #0x80
    movz w9, #3
    movk w9, #0x1000, lsl #16
    cmp w0, w9                    // MACH_SEND_INVALID_DEST
    b.ne Lbad
    mov x27, x26
    mov x5, x24
    bl Ltake                      // only the new member's packet was delivered
    sub w22, w22, #1
    cbnz w22, Lagain

    mov x0, x20
    mov w1, #1
    add x2, sp, #4
    mov x16, #-16
    svc #0x80
    cmp w0, #3                    // reserved names exhausted; no output
    b.ne Lbad
    ldr w9, [sp, #4]
    cmp w9, w26
    b.ne Lbad
    mov x30, x29
    ret
