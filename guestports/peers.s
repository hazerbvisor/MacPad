// Two independent linked guests, one fixed local send alias each. No
// invented selectors, host-written packets, reply rights or shared stacks.
.text
.p2align 2
.globl _mp_ports
_mp_ports:
    sub sp, sp, #3360
    mov x16, #20
    svc #0x80
    mov w25, w0                     // PID 1 is the service here
    mov x16, #-28
    svc #0x80
    cbz x0, Lbad
    mov x20, x0
    bl Lcreate
#ifdef MP_GUESTPORTS_BOOTSTRAP
    cmp w25, #1
    b.eq Lalias
    bl Lbootstrap
    mov w26, w23
    bl Lbootstrap
    cmp w23, w26
    b.ne Lbad
    bl Ldrop                        // two gets give two refs to the same name
    b Lalias_ok
Lalias:
#endif
    mov w23, #0x6303                // host grant; not a bus or receiver name
#ifdef MP_GUESTPORTS_BOOTSTRAP
Lalias_ok:
#endif
    mov x0, x20
    mov x1, x23
    mov x2, x23
    mov w3, #19                     // copy our send-only alias, then drop one
    mov x16, #-21
    svc #0x80
    cbnz x0, Lbad
    bl Ldrop
    mov x0, x20
    mov x1, x23
    mov w2, #1
    mov w3, #-1
    mov x16, #-19
    svc #0x80
    cmp w0, #17                     // send-only cannot destroy the remote queue
    b.ne Lbad
    mov x5, x23
    bl Lread
    movz w9, #0x4002
    movk w9, #0x1000, lsl #16
    cmp w0, w9                      // cannot receive from a send-only alias
    b.ne Lbad
    mov w19, #2
    cmp w25, #1
    b.eq Lservice

Lclient:
    add w22, w21, w19               // vary challenge with the local receive name
    bl Lsend
    cbnz x0, Lbad
    mov x5, x21
    bl Lread
    cbnz x0, Lbad
    ldr w9, [sp, #40]
    add w10, w22, #7
    cmp w9, w10
    b.ne Lbad
    sub w19, w19, #1
    cbnz w19, Lclient
    bl Lsend                        // after service replacement, old alias is dead
    movz w9, #3
    movk w9, #0x1000, lsl #16
    cmp w0, w9
    b.ne Lbad
    bl Ldrop
    b Ldone

Lservice:
    mov x0, x20
    mov w1, #3
    add x2, sp, #4
    mov x16, #-16
    svc #0x80
    cbnz x0, Lbad
    ldr w24, [sp, #4]
    mov x0, x20
    mov x1, x21
    mov x2, x24
    mov x16, #-20
    svc #0x80
    cbnz x0, Lbad
    mov x16, #362
    svc #0x80
    b.cs Lbad
    mov x28, x0
    mov x29, #0x4545
    movz w12, #0xfff8
    movk w12, #0x61, lsl #16
    stp xzr, xzr, [sp, #64]
    mov x27, xzr
    bl Lchange
Lrespond:
    mov x27, x21
    bl Lpoll
    mov x27, xzr
    bl Lpoll                        // EV_CLEAR, next request must rearm
    mov x5, x24
    bl Lread
    cbnz x0, Lbad
    ldr w22, [sp, #40]
    add w22, w22, #7                // derive the response from guest memory
    bl Lsend
    cbnz x0, Lbad
    sub w19, w19, #1
    cbnz w19, Lrespond
    mov x0, x20
    mov x1, x21
    mov w2, #1
    mov w3, #-1
    mov x16, #-19                   // retire the service, not its peer
    svc #0x80
    cbnz x0, Lbad
    mov x0, x20
    mov x16, #-18
    svc #0x80
    cbnz x0, Lbad
    bl Lcreate
    bl Ldrop                        // release live grant without closing peer
    mov x0, x28
    mov x16, #6
    svc #0x80
    b.cs Lbad
Ldone:
    mov w0, #42
    b Lexit
Lbad:
    mov w0, #65
Lexit:
    add sp, sp, #3360
    mov x16, #1
    svc #0x80

Lcreate:
    mov x0, x20
    mov w1, #1
    mov x2, sp
    mov x16, #-16
    svc #0x80
    cbnz x0, Lbad
    ldr w21, [sp]
    mov x0, x20
    mov x1, x21
    mov x2, x21
    mov w3, #20
    mov x16, #-21
    svc #0x80
    cbnz x0, Lbad
    ret
Ldrop:
    mov x0, x20
    mov x1, x23
    mov x16, #-18
    svc #0x80
    cbnz x0, Lbad
    ret
Lsend:
    add x0, sp, #16
    movz x1, #0x11
    movk x1, #4, lsl #32
    movz x2, #19
    movk x2, #28, lsl #32
    mov x3, x23
    movz x4, #0x253, lsl #32
    mov x5, xzr
    mov x6, xzr
    mov x7, xzr
    stp x2, x3, [sp, #16]
    stp x4, x22, [sp, #32]
    mov x16, #-47
    svc #0x80
    ret
Lread:
    add x0, sp, #16
    mov x1, #0x102
    mov x2, xzr
    mov x3, xzr
    mov x4, xzr
    lsl x5, x5, #32
    mov w6, #40
    mov x7, xzr
    mov x16, #-47
    svc #0x80
    cbnz x0, Lreturn
    ldr w9, [sp, #28]
    cmp w9, w21                     // private local name, not sender's alias
    b.ne Lbad
    ldr w9, [sp, #36]
    cmp w9, #0x253
    b.ne Lbad
Lreturn:
    ret

#ifdef MP_GUESTPORTS_BOOTSTRAP
// Bootstrap acquisition only. It does not issue a private launchd RPC.
// The linked loader created the private reply name 0x203 at mach_init.
Lbootstrap:
    add x0, sp, #16
    mov x1, #3
    movk x1, #2, lsl #32              // MACH64_SEND_KOBJECT_CALL
    mov x2, #0x1513                   // COPY_SEND, MAKE_SEND_ONCE
    movk x2, #36, lsl #32
    mov w3, w20
    movk x3, #0x203, lsl #32
    movz x4, #3409, lsl #32           // task_get_special_port
    movz x5, #0x203, lsl #32
    mov w6, #64
    mov x7, xzr
    movz x9, #1, lsl #32              // NDR little endian
    mov w10, #4                      // TASK_BOOTSTRAP_PORT
    stp x2, x3, [sp, #16]
    stp x4, x9, [sp, #32]
    str w10, [sp, #48]
    mov x16, #-47
    svc #0x80
    cbnz x0, Lbad
    ldp x9, x10, [sp, #16]
    movz x11, #0x1200                 // local PORT_SEND_ONCE
    movk x11, #0x8000, lsl #16        // complex reply
    movk x11, #40, lsl #32
    cmp x9, x11
    b.ne Lbad
    cmp x10, x5
    b.ne Lbad
    ldr x9, [sp, #32]
    movz x11, #3509, lsl #32
    cmp x9, x11
    b.ne Lbad
    ldr w9, [sp, #40]
    cmp w9, #1                       // single port descriptor
    b.ne Lbad
    ldr w23, [sp, #44]               // guest-local name from descriptor
    cbz w23, Lbad
    ldp x9, x10, [sp, #48]
    movz x11, #17, lsl #48            // PORT_SEND, no pads or type bits
    cmp x9, x11
    b.ne Lbad
    movz x11, #8, lsl #32             // minimal format-0 trailer
    cmp x10, x11
    b.ne Lbad
    ret
#endif

#include "events.inc"
