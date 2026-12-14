// Only built for QEMU's isolated virt machine with TCG. No host PAC or firmware.
.section .text.startup,"ax"
.globl _start
_start:
    mov x0, #0x41000000        // stack in QEMU's private guest RAM
    mov sp, x0
    mov x0, #0x10
    movk x0, #0x8010, lsl #16 // T0SZ/T1SZ = 16; TBI off; TG1 = 4K
    msr tcr_el1, x0
    mrs x0, sctlr_el1
    orr x0, x0, #0x80000000    // EnIA
    msr sctlr_el1, x0
    isb
    bl test_vectors

    // PL011 UART, then PSCI SYSTEM_OFF. No semihosting or guest files.
    mov x1, #0x09000000
1:  ldrb w2, [x0], #1
    cbz w2, 2f
    strb w2, [x1]
    b 1b
2:  mov x0, #0x84000000
    add x0, x0, #8
    hvc #0
    b .
