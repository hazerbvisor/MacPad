// Original test guest. The test checks code identity and the mapped
// extents separately. This is a deliberately narrow, zero-based v0 fixture,
// not general dyld. No stack, imports, host pointers or fixups in __text.
//
// x9 is the slide. x10 points to starts_in_image. Read each segment start
// from the table before following it. Exact bounds are those of this input:
// four nonoverlapping records at +32/+56/+88/+112, ending at +136.
.macro segment index, delta, page, count, slot
    ldr w1, [x10, #(4 + 4 * \index)]
    cmp w1, #\delta
    b.ne Lbad
    add x1, x10, x1
    ldp w2, w3, [x1]              // size, page_size | pointer_format << 16
    cmp w2, #(22 + 2 * \count)
    b.ne Lbad
    cmp w3, w8                   // 16 KiB, USERLAND24
    b.ne Lbad
    ldr x4, [x1, #8]             // segment_offset
    cmp x4, #(4 * \page), lsl #12
    b.ne Lbad
    ldr w5, [x1, #16]
    cbnz w5, Lbad                // max_valid_pointer
    ldrh w5, [x1, #20]
    cmp w5, #\count
    b.ne Lbad
    ldrh w6, [x1, #22]           // one chain at the start of each page
    cbnz w6, Lbad
    add \slot, x9, x4
    add \slot, \slot, x6
.endm

.text
.p2align 12
.globl _main
_main:
Ltarget:
.ifdef MP_SELF_CALL
    // Separate target, reached only by the authenticated guest tail call.
    // Verify the ordinary pointer in the sealed segment names this code.
    ldr x0, [x19]
    adr x1, Ltarget
    cmp x0, x1
    b.ne Lbad
    mov w0, #42
    ret
.globl _bootstrap
_bootstrap:
Lbootstrap:
.endif
    adr x7, Ltarget
    sub x9, x7, #1, lsl #12     // the fixture's target is at +0x1000
    cbz x9, Lbad
    and x0, x9, #0x3fff
    cbnz x0, Lbad
    lsr x0, x9, #48
    cbnz x0, Lbad
    add x0, x9, #31, lsl #12
    add x0, x0, #4095
    lsr x0, x0, #48             // all 8 pages fit the guest low 48 bits
    cbnz x0, Lbad
    sub x7, x7, x9              // expected image-relative target

    // Find the table and its containing segment. Check command lengths
    // against the remaining byte count before reading any command payload.
    ldp w11, w12, [x9, #16]     // ncmds, sizeofcmds
    cbz w11, Lbad
    cmp w11, #32
    b.hi Lbad
    cmp w12, #4064
    b.hi Lbad
    add x10, x9, #32
    movz x13, #0                // segment ordinal
    movz x14, #0                // LC_DYLD_CHAINED_FIXUPS
    movz x15, #0                // __LINKEDIT
    movz x6, #0                 // next contiguous vmaddr/fileoff
    movz x8, #0                 // LC_UNIXTHREAD found
    movz w16, #0x34
    movk w16, #0x8000, lsl #16
Lscan:
    cmp x12, #8
    b.lo Lbad
    ldp w0, w1, [x10]
    cmp w1, #8
    b.lo Lbad
    and w2, w1, #7
    cbnz w2, Lbad
    cmp x1, x12
    b.hi Lbad
    sub x12, x12, x1
    cmp w0, #0x19               // LC_SEGMENT_64
    b.ne Lother
    add w13, w13, #1
    cmp w1, #72
    b.lo Lbad
    ldp x2, x3, [x10, #24]      // vmaddr, vmsize
    ldp x4, x5, [x10, #40]      // fileoff, filesize
    cmp x2, x6
    b.ne Lbad
    cmp x4, x6
    b.ne Lbad
    cmp w13, #7
    b.eq Llinkedit
    b.hi Lbad
    cmp w1, #152
    b.ne Lbad
    cmp x3, x5
    b.ne Lbad
    cmp w13, #3                 // __AUTH_CONST spans two pages
    b.ne Lonepage
    cmp x3, #8, lsl #12
    b.ne Lbad
    b Ldata
Lonepage:
    cmp x3, #4, lsl #12
    b.ne Lbad
    cmp w13, #1
    b.eq Lnext
    cmp w13, #6
    b.eq Lnext
Ldata:
.ifdef MP_SELF_SEAL
    cmp w13, #2
    b.ne LnotConst
    ldr w2, [x10, #68]          // only __DATA_CONST has SG_READ_ONLY
    cmp w2, #16
    b.ne Lbad
    mov x29, x10                // validated, immutable segment command
LnotConst:
.endif
    ldp w2, w4, [x10, #56]      // maximum and initial permissions: RW
    cmp w2, #3
    b.ne Lbad
    cmp w4, #3
    b.ne Lbad
    ldp x2, x4, [x10, #104]     // section addr, size
    cmp x2, x6
    b.ne Lbad
    sub x5, x3, #4, lsl #12
    add x5, x5, #8
    cmp x4, x5
    b.ne Lbad
    ldr w2, [x10, #120]         // section offset
    cmp x2, x6
    b.ne Lbad
Lnext:
    add x6, x6, x3
    b Ladvance
Llinkedit:
    cmp w1, #72
    b.ne Lbad
    cmp x3, #4, lsl #12
    b.ne Lbad
    cmp x5, x3
    b.hi Lbad
    mov x15, x10
    b Ladvance
Lother:
    cmp w0, #5
    b.ne Lfixups
    cbnz x8, Lbad
    cmp w1, #288
    b.ne Lbad
    ldr x2, [x10, #272]
.ifdef MP_SELF_CALL
    adr x3, Lbootstrap
    sub x3, x3, x9
    cmp x2, x3
.else
    cmp x2, x7
.endif
    b.ne Lbad
    mov x8, x10
    b Ladvance
Lfixups:
    cmp w0, w16
    b.ne Ladvance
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
    cbz x15, Lbad
    cbz x8, Lbad

    ldp w0, w1, [x14, #8]       // dataoff, datasize
    ldp x2, x3, [x15, #40]      // __LINKEDIT fileoff, filesize
    sub x4, x0, x2
    cmp x4, x3
    b.hi Lbad
    sub x3, x3, x4
    cmp x1, x3
    b.hi Lbad
    cmp w1, #176
    b.ne Lbad
    add x10, x9, x0
    ldp w2, w3, [x10]           // fixups_version, starts_offset
    cbnz w2, Lbad
    cmp w3, #32
    b.ne Lbad
    ldp w4, w5, [x10, #8]       // imports and symbols immediately after starts
    cmp w4, #168
    b.ne Lbad
    cmp w5, #168
    b.ne Lbad
    ldp w4, w5, [x10, #16]      // zero imports, imports format 1
    cbnz w4, Lbad
    cmp w5, #1
    b.ne Lbad
    ldr w4, [x10, #24]          // symbols format
    cbnz w4, Lbad
    add x10, x10, x3
    ldp w4, w5, [x10]           // seven segments, no __TEXT starts
    cmp w4, #7
    b.ne Lbad
    cbnz w5, Lbad
    ldr x4, [x10, #24]          // no __TPRO_CONST or __LINKEDIT starts
    cbnz x4, Lbad
    movz w8, #0x4000
    movk w8, #12, lsl #16
    segment 1, 32, 1, 1, x19
    segment 2, 56, 2, 2, x20
    ldrh w6, [x1, #24]          // second __AUTH_CONST page
    cbnz w6, Lbad
    ldrh w5, [x1, #4]
    add x21, x20, x5
    add x21, x21, x6
    segment 3, 88, 4, 1, x22
    segment 4, 112, 5, 1, x23

    // Check all five *original* chain words before signing or storing.
    // Exact comparisons disallow binds, tags and every nonzero next link.
    ldr x24, [x19]
    cmp x24, x7
    b.ne Lbad
    ldr x25, [x20]
    movz w2, #0x1234
    movk w2, #0x8001, lsl #16   // authenticated, IA, address diversity
    lsr x1, x25, #32
    cmp w1, w2
    b.ne Lbad
    cmp w25, w7
    b.ne Lbad
    ldr x26, [x21]
    cmp x26, x25
    b.ne Lbad
    ldr x27, [x22]
    cmp x27, x7
    b.ne Lbad
    ldr x28, [x23]
    cmp x28, x7
    b.ne Lbad

    add x24, x9, x24
    add x27, x9, x27
    add x28, x9, x28
    add x16, x9, w25, uxtw
    ubfx x3, x25, #32, #16
    orr x17, x20, x3, lsl #48
    pacia x16, x17              // synthetic guest IA only, never host PAC
    mov x25, x16
    add x16, x9, w26, uxtw
    ubfx x3, x26, #32, #16
    orr x17, x21, x3, lsl #48
    pacia x16, x17
    mov x26, x16

    str x24, [x19]
    str x25, [x20]
    str x26, [x21]
    str x27, [x22]
    str x28, [x23]
.ifdef MP_SELF_SEAL
    // Request exactly this segment's range. A supervised guest SVC must
    // prove the writes and seal it; no host mprotect or syscall forwarding.
    ldp x0, x1, [x29, #24]
    add x0, x0, x9
    cmp x0, x19
    b.ne Lbad
    cmp x1, #4, lsl #12
    b.ne Lbad
    movz x2, #1                 // PROT_READ
    movz x16, #74               // guest BSD mprotect
    cmp x0, #0                  // prime carry; handler must clear it
    svc #0x80
    b.cs Lbad
    cbnz x0, Lbad
    cbnz x1, Lbad
.endif
    ldr x0, [x19]
    cmp x0, x24
    b.ne Lbad
    ldr x0, [x20]
    cmp x0, x25
    b.ne Lbad
    ldr x0, [x21]
    cmp x0, x26
    b.ne Lbad
    ldr x0, [x22]
    cmp x0, x27
    b.ne Lbad
    ldr x0, [x23]
    cmp x0, x28
    b.ne Lbad
.ifdef MP_SELF_CALL
    // Reload the first IA slot from the guest, not the staged register.
    ldr x16, [x20]
    mov x17, x20
    movk x17, #0x1234, lsl #48
    braa x16, x17
.else
    mov w0, #42
.ifdef MP_SELF_SEAL
    str xzr, [x19]              // must fault; fall through to reject if not
.else
    ret
.endif
.endif
Lbad:
    mov w0, #64
    ret

// Same relocation inputs as profile7.s. Only the linker creates chain data.
.section __DATA_CONST,__const,regular
.p2align 3
    .quad _main

.section __AUTH_CONST,__const,regular
.p2align 3
    .quad _main@AUTH(ia, 0x1234, addr)
    .space 16376
    .quad _main@AUTH(ia, 0x1234, addr)

.data
.p2align 3
    .quad _main

.section __DATA_DIRTY,__data,regular
.p2align 3
    .quad _main
