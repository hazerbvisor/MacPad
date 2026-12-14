// Linked metadata supplies both offsets; these guard words are not fixups.
.section __DATA_CONST,__const
.p2align 3
Lconst:
    .quad 0x1111111111111111
.ifdef MP_SPACED
    .quad 0x2222222222222222
.endif
    .quad Lfirst
    .quad 0x3333333333333333
.ifdef MP_SPACED
    .quad 0x4444444444444444
.endif
    .quad Lsecond
    .quad 0x5555555555555555
Lend:

.data
.p2align 3
Lfirst:
    .long 17, 0x41414141
Lsecond:
    .long 25, 0x42424242

.text
.p2align 10
.ifdef MP_COMBINED
.private_extern _mp_rebase
_mp_rebase:
.else
.globl _mp_walk
_mp_walk:
.endif
    adrp x9, ___dso_handle@PAGE
    add x9, x9, ___dso_handle@PAGEOFF
    cbz x9, Lbad
    and x0, x9, #4095
    cbnz x0, Lbad

    // The mapper already validated the segment extents and header. Locate
    // LC_DYLD_CHAINED_FIXUPS rather than assuming its position in the file.
    ldp w11, w12, [x9, #16]     // ncmds, sizeofcmds
    cmp w11, #9
    b.ne Lbad
    cmp w12, #992
    b.hi Lbad
    add x10, x9, #32
    movz x13, #0                // segment ordinal
    movz x14, #0                // fixups command
    movz x15, #0                // linkedit command
    movz w2, #0x34
    movk w2, #0x8000, lsl #16
Lscan:
    cmp x12, #8
    b.lo Lbad
    ldp w0, w1, [x10]
    cmp w1, #8
    b.lo Lbad
    and w3, w1, #7
    cbnz w3, Lbad
    sub x12, x12, x1
    cmp x12, #992               // reject unsigned underflow
    b.hi Lbad
    cmp w0, #0x19
    b.ne Lother
    add w13, w13, #1
.ifdef MP_PROTECT
    cmp w13, #2
    b.ne LnotConst
    cmp w1, #152
    b.ne Lbad
    ldr w8, [x10, #68]          // SG_READ_ONLY
    cmp w8, #16
    b.ne Lbad
    ldp x19, x20, [x10, #24]    // segment vmaddr, vmsize
    add x19, x19, x9            // preferred base zero, x9 is slide
LnotConst:
.endif
    cmp w13, #4                 // profile pins __LINKEDIT as fourth segment
    b.ne Ladvance
    cmp w1, #72
    b.ne Lbad
    mov x15, x10
    b Ladvance
Lother:
    sub w3, w0, w2
    cbnz w3, Ladvance
    cbnz x14, Lbad
    cmp w1, #16
    b.ne Lbad
    mov x14, x10
Ladvance:
    add x10, x10, x1
    sub w11, w11, #1
    cbnz w11, Lscan
    cbnz x12, Lbad
    cbz x14, Lbad
    cmp w13, #4
    b.ne Lbad

    // Prove the entire table fits the file-backed part of __LINKEDIT
    // before loading from it. The seed has vmaddr == fileoff, base zero.
    ldp w0, w1, [x14, #8]       // fixups offset and length
    ldp x2, x3, [x15, #40]      // fileoff, filesize
    ldr x4, [x15, #24]
    sub x4, x4, x2
    cbnz x4, Lbad
    cmp x3, #4095
    b.hi Lbad
    sub x4, x0, x2
    cmp x4, #4095
    b.hi Lbad
    cmp w1, #80                 // padded header + starts + one page record
    b.ne Lbad
    sub x3, x3, x4
    sub x3, x3, x1
    cmp x3, #4095
    b.hi Lbad
    add x10, x9, x0             // dyld_chained_fixups_header
    ldp w2, w3, [x10]           // version, starts offset
    cbnz w2, Lbad
    cmp w3, #32                 // v0 header plus 4 zero padding bytes
    b.ne Lbad
    ldp w5, w6, [x10, #8]
    sub w5, w5, w1             // absent imports and symbols at table end
    sub w6, w6, w1
    orr w5, w5, w6
    cbnz w5, Lbad
    ldp w5, w6, [x10, #16]
    cbnz w5, Lbad
    cmp w6, #1
    b.ne Lbad
    ldr x5, [x10, #24]          // symbols_format and padding
    cbnz x5, Lbad

    add x10, x10, x3            // starts_in_image
    ldp w5, w6, [x10]
    cmp w5, #4
    b.ne Lbad
    cbnz w6, Lbad
    ldp w5, w6, [x10, #8]      // __DATA_CONST, __DATA
    cbnz w6, Lbad
    ldr x6, [x10, #16]          // __LINKEDIT and padding
    cbnz x6, Lbad
    cmp w5, #24                 // exact padded starts span; 24 bytes remain
    b.ne Lbad

    add x10, x10, x5            // starts_in_segment
    ldr w5, [x10]
    cmp w5, #24
    b.ne Lbad
    ldrh w5, [x10, #4]
    cmp w5, #4, lsl #12
    b.eq Lpage
    cmp w5, #1, lsl #12
    b.ne Lbad
Lpage:
    ldrh w5, [x10, #6]
    cmp w5, #2                  // DYLD_CHAINED_PTR_64 only
    b.ne Lbad
    ldr x5, [x10, #8]           // segment_offset, not a host address
    adrp x12, Lconst@PAGE
    add x12, x12, Lconst@PAGEOFF
    sub x6, x12, x9
    sub x6, x6, x5
    cbnz x6, Lbad
    ldr w6, [x10, #16]
    cbnz w6, Lbad
    ldrh w6, [x10, #20]
    cmp w6, #1
    b.ne Lbad
    ldrh w6, [x10, #22]         // single page_start
    cmp w6, #(Lend-Lconst-8)
    b.hi Lbad
    and w7, w6, #7
    cbnz w7, Lbad
    add x1, x9, x5
    add x1, x1, x6              // first slot
    adrp x13, Lfirst@PAGE
    add x13, x13, Lfirst@PAGEOFF
    sub x13, x13, x9            // allowed target section, unslid

    // Decode the two plain words. Validate both targets, next strides and
    // marker contents before changing either slot. No imports/high tags.
    ldr x5, [x1]
    tbnz x5, #63, Lbad
    ubfx x6, x5, #36, #15
    cbnz x6, Lbad
    ubfx x2, x5, #0, #36
    sub x6, x2, x13
    cbnz x6, Lbad
    add x2, x2, x9
    ldr w7, [x2]
    cmp w7, #17
    b.ne Lbad
    ubfx x6, x5, #51, #12
    cbz x6, Lbad                // chain cannot end after just one word
    tbnz x6, #0, Lbad           // four-byte stride must preserve 8 alignment
    sub x3, x1, x12
    add x3, x3, x6, lsl #2
    cmp x3, #(Lend-Lconst-8)
    b.hi Lbad
    add x3, x12, x3
    ldr x5, [x3]
    lsr x6, x5, #36             // no bind, tag, reserved bits or third hop
    cbnz x6, Lbad
    sub x6, x5, x13
    cmp x6, #8
    b.ne Lbad
    add x4, x5, x9
    ldr w7, [x4]
    cmp w7, #25
    b.ne Lbad

    str x2, [x1]
    str x4, [x3]
.ifdef MP_PROTECT
    mov x21, x1
.ifdef MP_INIT
    // The two cached guest names go into writable __data, not __const.
    mov x16, #-28
    svc #0x80
    cbz w0, Lbad
    mov w22, w0
    str w0, [x2, #4]
    mov x16, #-26
    svc #0x80
    cbz w0, Lbad
    sub w23, w22, w0
    cbz w23, Lbad
    str w0, [x4, #4]
    movz x24, #0x4000
    movk x24, #0xffff, lsl #16
    movk x24, #0xf, lsl #32
    ldrb w25, [x24, #0x37]      // kernel page shift
    ldrb w26, [x24, #0x25]      // user page shift (ARM64)
    sub w27, w25, w26
    cbnz w27, Lbad
    cmp w26, #14                // fixture expects a 16 KiB guest
    b.ne Lbad
.endif
.ifdef MP_COMBINED
    // A reserved but empty guest region must fail before copyout.
    sub sp, sp, #16
    str x19, [sp]
    mov x0, sp
    movz x16, #294
    cmp xzr, x19                 // prime carry clear
    svc #0x80
    b.cc Lbad
    cmp x0, #12
    b.ne Lbad
    ldr x22, [sp]
    add sp, sp, #16
    sub x22, x22, x19
    cbnz x22, Lbad
.ifdef MP_FILES
    // Preserve the loaded chain state and return address while the guest
    // itself looks up and checks a pair of read-only synthetic headers.
    stp x19, x20, [sp, #-48]!
    stp x21, x3, [sp, #16]
    str x30, [sp, #32]
    bl _mp_cache_probe
    ldr x30, [sp, #32]
    ldp x21, x3, [sp, #16]
    ldp x19, x20, [sp], #48
    cmp x0, #42
    b.ne Lbad
.endif
.endif
    mov x0, x19
    mov x1, x20
    movz w2, #1                 // PROT_READ
    movz x16, #74               // guest BSD mprotect
    cmp x0, #0                  // prime carry, require success to clear it
    svc #0x80
    b.cs Lbad
    cbnz x0, Lbad
    cbnz x1, Lbad
    mov x1, x21
.endif
    ldr x5, [x1]
    ldr x6, [x3]
    ldr w0, [x5]
    ldr w7, [x6]
    add w0, w0, w7
.ifdef MP_PROTECT
.ifndef MP_COMBINED
    str xzr, [x1]               // negative control: must now fault
.endif
.endif
    ret
Lbad:
    movz w0, #64
    ret
