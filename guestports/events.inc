// Entered only by the extended build of the same original app. The first
// set X24 currently contains X26. The first port X21 is detached.
#ifndef MP_GUESTPORTS_PEERS
Levents:
    sub sp, sp, #3312
    str x30, [sp, #3296]
    movz x16, #362                // kqueue
    svc #0x80
    b.cs Lbad
    cmp x0, #3
    b.lo Lbad
    mov x28, x0
    svc #0x80
    b.cc Lbad
    cmp x0, #24                   // one descriptor maximum
    b.ne Lbad

    movz x29, #0x456
    movk x29, #0xdead, lsl #48    // opaque cookie, never a pointer
    movz w12, #0xfff8             // EVFILT_MACHPORT
    movk w12, #0x61, lsl #16      // ADD | CLEAR | RECEIPT
    stp xzr, xzr, [sp, #64]       // {0,0} poll timeout
    mov x27, xzr
    bl Lchange
    mov x3, x26
    bl Lpost
    mov x27, x26
    bl Lpoll
    mov x27, xzr
    bl Lpoll                      // EV_CLEAR, no second notification
    mov x27, x26
    mov x5, x24
    bl Ltake                      // readiness did not consume the packet

    mov x3, x21
    bl Lpost
    mov x27, xzr
    bl Lpoll                      // pending but not a member
    mov x1, x21
    mov x2, x24
    bl Lmove
    mov x27, x21
    bl Lpoll                      // moving in a ready member rearms the set
    mov x5, x24
    bl Ltake
    mov x1, x21
    mov x2, xzr
    bl Lmove

    movk w12, #0x62, lsl #16      // DELETE | CLEAR | RECEIPT
    mov x27, xzr
    bl Lchange
    mov w27, #2                   // repeat delete: ENOENT in receipt
    bl Lchange
    mov x3, x26
    bl Lpost
    mov x27, xzr
    bl Lpoll                      // no longer watching
    mov x27, x26
    mov x5, x24
    bl Ltake

    mov x0, x28
    movz x16, #6
    svc #0x80
    b.cs Lbad
    cbnz x0, Lbad
    mov x0, x28
    svc #0x80
    b.cc Lbad
    cmp x0, #9                    // stale virtual descriptor
    b.ne Lbad
    ldr x30, [sp, #3296]
    add sp, sp, #3312
    ret

#endif

Lchange:
    stp x24, x12, [sp, #96]
    stp xzr, x29, [sp, #112]
    mov x0, x28
    add x1, sp, #96
    movz w2, #1
    mov x3, x1                    // same input/output event
    movz w4, #1
    mov x5, xzr
    movz x16, #363
    svc #0x80
    b.cs Lbad
    cmp x0, #1
    b.ne Lbad
    orr w11, w12, #0x40000000     // EV_ERROR receipt, data = errno or 0
    b Lrecord

Lpoll:
    str x29, [sp, #96]
    str x29, [sp, #128]
    mov x0, x28
    mov x1, xzr
    mov x2, xzr
    add x3, sp, #96
    movz w4, #100                 // advertise a full 100-event output span
    add x5, sp, #64
    movz x16, #363
    svc #0x80
    b.cs Lbad
    ldr x9, [sp, #128]
    cmp x9, x29
    b.ne Lbad
    cbnz x27, Lready
    cbnz x0, Lbad
    ldr x9, [sp, #96]
    cmp x9, x29                   // no event, no output
    b.ne Lbad
    ret
Lready:
    cmp x0, #1
    b.ne Lbad
    mov w11, w12
Lrecord:
    ldp x9, x10, [sp, #96]
    cmp x9, x24
    b.ne Lbad
    cmp x10, x11
    b.ne Lbad
    ldp x9, x10, [sp, #112]
    cmp x9, x27
    b.ne Lbad
    cmp x10, x29
    b.ne Lbad
    ret
