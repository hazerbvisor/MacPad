// Original, SDK-free LC_MAIN. Exercise a local service mailbox, not launchd.
// w19 = sequence; w20 = task name; w21 = service name; w22 = first byte.
.text
.p2align 2
.globl _mp_ports
_mp_ports:
    sub sp, sp, #64
    ldr x9, [x1, #8]
    ldrb w22, [x9]
    movz x16, #20                 // virtual getpid
    svc #0x80
    cmp x0, #1
    b.ne Lbad
    mov x16, #-28                 // task_self_trap, not a host-supplied name
    svc #0x80
    cbz x0, Lbad
    mov w20, w0
    movz w9, #0xcafe
    str w9, [sp, #4]
    str wzr, [sp]
    movz x1, #1                   // MACH_PORT_RIGHT_RECEIVE
    mov x2, sp
    mov x16, #-16
    svc #0x80
    cmp w0, #6                    // virtual port table full
    b.eq Lshort
    cbnz x0, Lbad
    ldp w21, w10, [sp]
    cmp w10, w9
    b.ne Lbad
    cbz w21, Lbad
    cmp w21, w20
    b.eq Lbad
    add w22, w22, w21             // bind data to caller input and returned name

    // 24-byte header followed by one word; vary the body in place to
    // require copies, not retained guest pointers.
    movz x2, #19                  // COPY_SEND
    movk x2, #28, lsl #32
    mov w3, w21
    movz x4, #0x68, lsl #32
    movk x4, #0xda7a, lsl #48     // signed-looking message ID
    stp x2, x3, [sp, #16]
    str x4, [sp, #32]
    str w22, [sp, #40]
    movz x5, #0
    movz x6, #0
    movz x7, #0
    movz x1, #0x11                // SEND_MSG | SEND_TIMEOUT
    movk x1, #4, lsl #32          // SEND_MQ_CALL
    add x0, sp, #16
    mov x16, #-47
    svc #0x80                     // receiving alone must not authorize send
    movz w9, #3
    movk w9, #0x1000, lsl #16
    cmp w0, w9
    b.ne Lbad

    mov w0, w20
    mov w1, w21
    mov w2, w21
    movz w3, #20                  // MAKE_SEND for the same name
    mov x16, #-21
    svc #0x80
    cbnz x0, Lbad

    movz x1, #0x11
    movk x1, #4, lsl #32
    ldp x2, x3, [sp, #16]
    movz w19, #0
    mov x16, #-47
Lsend:
    add w9, w22, w19
    str w9, [sp, #40]
    add x0, sp, #16
    svc #0x80
    cmp w19, #5
    b.eq Lfull
    cbnz x0, Lbad
    add w19, w19, #1
    b Lsend
Lfull:
    movz w9, #4
    movk w9, #0x1000, lsl #16
    cmp w0, w9                    // sixth send must time out
    b.ne Lbad
    movz w19, #0
    mov x23, x4
    movz x1, #0x102               // RCV_MSG | RCV_TIMEOUT
    movz x2, #0
    movz x3, #0
    movz x4, #0
    lsl x5, x21, #32
    movz x6, #40
    mov w9, #-1
    str w9, [sp, #52]             // guard past the returned trailer
Lreceive:
    stp xzr, xzr, [sp, #16]
    stp xzr, xzr, [sp, #32]
    str wzr, [sp, #48]
    add x0, sp, #16
    svc #0x80
    cmp w19, #5
    b.eq Lempty
    cbnz x0, Lbad
    ldp x9, x10, [sp, #16]
    movz x11, #0x1100
    movk x11, #28, lsl #32
    cmp x9, x11
    b.ne Lbad
    cmp x10, x5
    b.ne Lbad
    ldp x9, x10, [sp, #32]
    cmp x9, x23
    b.ne Lbad
    add w11, w22, w19
    cmp x10, x11                  // payload, plus trailer type zero
    b.ne Lbad
    strb w10, [sp, #8]           // keep the received byte for virtual stdout
    ldp w9, w10, [sp, #48]
    cmp w9, #8
    b.ne Lbad
    add w10, w10, #1
    cbnz w10, Lbad
    add w19, w19, #1
    b Lreceive
Lempty:
    movz w9, #0x4003
    movk w9, #0x1000, lsl #16
    cmp w0, w9
    b.ne Lbad
    movz x0, #1
    add x1, sp, #8
    movz x2, #1
    movz x16, #4
    svc #0x80
    cmp x0, #1
    b.ne Lbad
    movz x0, #42
    b Lexit
Lshort:
    ldr w10, [sp]
    cbnz w10, Lbad
    b Lexit
Lbad:
    movz x0, #65
Lexit:
    add sp, sp, #64
    movz x16, #1
    svc #0x80
