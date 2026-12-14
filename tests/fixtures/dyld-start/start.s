// A private first-entry probe, not an implementation of Apple's dyld.
// Read the caller's guest stack, not LC_MAIN argument registers. Use only
// bounded reads of the expected strings, including the last NUL of each.
.text
.ifndef MP_CACHE_ENTRY
.p2align 10
.ifdef MP_COMBINED
.globl _mp_walk
_mp_walk:
.else
.globl _mp_start
_mp_start:
.endif
    ldp x9, x10, [sp]
    cbz x9, Lbad
    sub x10, x10, #2
    cbnz x10, Lbad
    ldr w11, [x9]
    movz w12, #0xfacf
    movk w12, #0xfeed, lsl #16
    sub w11, w11, w12
    cbnz w11, Lbad

    ldp x9, x10, [sp, #16]  // argv[0], argv[1]
    ldp x11, x13, [sp, #32] // NULL, envp[0]
    cbnz x11, Lbad
    ldp x11, x14, [sp, #48] // NULL, apple[0]
    cbnz x11, Lbad
    ldr x11, [sp, #64]      // NULL
    cbnz x11, Lbad
    cbz x9, Lbad
    cbz x10, Lbad
    cbz x13, Lbad
    cbz x14, Lbad

.macro check8 base,off,a,b,c,d
    ldr x11, [\base, #\off]
    movz x12, #\a
    movk x12, #\b, lsl #16
    movk x12, #\c, lsl #32
    movk x12, #\d, lsl #48
    sub x11, x11, x12
    cbnz x11, Lbad
.endm

    // "mp-probe\0", "7\0"
    check8 x9, 0, 0x706d, 0x702d, 0x6f72, 0x6562
    ldrb w11, [x9, #8]
    cbnz w11, Lbad
    ldrh w11, [x10]
    sub w11, w11, #0x37
    cbnz w11, Lbad

    // "MACPAD_PROBE=1\0" (15 bytes)
    check8 x13, 0, 0x414d, 0x5043, 0x4441, 0x505f
    ldr w11, [x13, #8]
    movz w12, #0x4f52
    movk w12, #0x4542, lsl #16
    sub w11, w11, w12
    cbnz w11, Lbad
    ldrh w11, [x13, #12]
    movz w12, #0x313d
    sub w11, w11, w12
    cbnz w11, Lbad
    ldrb w11, [x13, #14]
    cbnz w11, Lbad

    // "executable_path=/mp-probe\0" (26 bytes)
    check8 x14, 0,  0x7865, 0x6365, 0x7475, 0x6261
    check8 x14, 8,  0x656c, 0x705f, 0x7461, 0x3d68
    check8 x14, 16, 0x6d2f, 0x2d70, 0x7270, 0x626f
    ldrh w11, [x14, #24]
    sub w11, w11, #0x65
    cbnz w11, Lbad

.ifdef MP_TRANSFER
.ifdef MP_CLOCK
    // Opt-in fixture only. Sample the guest clock before scanning LC_MAIN.
    movz x9, #0xc000
    movk x9, #0xffff, lsl #16
    movk x9, #0xf, lsl #32
    ldrb w10, [x9, #0x91]
    cbnz w10, Lbad
    ldr x11, [x9, #0x98]
    ldrb w10, [x9, #0x90]
    cbnz w10, Lbad
    mov w16, #-3
    svc #0x80
    ldr x12, [x9, #0x98]
    eor x13, x11, x12
    cbnz x13, Lbad            // this test freezes the clock for the transfer
    add x19, x0, x11          // preserve virtual continuous ticks across trace
    ldr w10, [x9, #0x100]     // guest marker gate
    tbz w10, #0, Lbad
    movz w0, #0x34            // DBG_DYLD_TIMING_BOOTSTRAP_START
    movk w0, #0x1f07, lsl #16
    movz x1, #0
    movz x2, #0
    movz x3, #0
    movz x4, #0
    ldr w10, [x9, #0x100]     // guest trace wrapper gate
    tbz w10, #0, Lbad
    movz x16, #179
    svc #0x80
    cbnz x0, Lbad
.endif
.ifdef MP_COMBINED
.ifdef MP_CACHE_RESTART
    str x19, [sp, #-16]!       // preserve the initial continuous timestamp
.endif
    bl _mp_rebase              // same loader, same stack, no host continuation
    movz x30, #0
    cmp w0, #42
    b.ne Lbad
.endif
.ifdef MP_CACHE_RESTART
    ldr x4, [sp], #16
    b _mp_cache_probe          // sealed disk code, no continuation here
.else
    b Lscan
.endif
.else
    movz w0, #42
    ret
.endif
.endif  // !MP_CACHE_ENTRY
Lbad:
    movz w0, #64
    ret

.ifndef MP_CACHE_RESTART
.ifdef MP_TRANSFER
Lscan:
    // Find the app's LC_MAIN, never an entry address supplied in a register.
    // mp_image has independently checked the segments and __text extents.
    ldr x9, [sp]              // main mach_header_64 guest address
    ldr w14, [x9, #12]
    cmp w14, #2               // MH_EXECUTE
    b.ne Lbad
    ldp w10, w11, [x9, #16]   // ncmds, sizeofcmds
    cbz w10, Lbad
    cmp w10, #32
    b.hi Lbad
    cmp w11, #4095
    b.hi Lbad
    add x5, x11, #32          // first permissible entry offset
    add x12, x9, #32          // next command
    movz w15, #0x28
    movk w15, #0x8000, lsl #16
    movz x17, #0
Lnext:
    cmp x11, #8
    b.lo Lbad
    ldp w13, w14, [x12]       // cmd, cmdsize
    cmp w14, #8
    b.lo Lbad
    movz x6, #7
    and x6, x14, x6
    cbnz x6, Lbad
    sub x11, x11, x14
    cmp x11, #4095            // unsigned underflow if command exceeds span
    b.hi Lbad
    sub w13, w13, w15
    cbnz w13, Ladvance
    cbnz x17, Lbad            // duplicate LC_MAIN
    cmp w14, #24
    b.ne Lbad
    ldp x17, x6, [x12, #8]    // entryoff, stacksize
    cbnz x6, Lbad
    cbz x17, Lbad
Ladvance:
    add x12, x12, x14
    sub w10, w10, #1
    cbnz w10, Lnext
    cbnz x11, Lbad
.ifdef MP_COMBINED
    // The combined guest and bootroute both require 16 KiB pages.
    // The mapper and final handoff independently enforce __text bounds.
    cmp x17, #4, lsl #12
    b.hs Lbad
    sub x6, x17, x5           // reject underflow into the load commands
    cmp x6, #4, lsl #12
    b.hs Lbad
.else
    cmp x17, #4095            // this app's entry is in the first 4 KiB
    b.hi Lbad
    sub x6, x17, x5
    cmp x6, #4095             // missing or before end of load commands
    b.hi Lbad
.endif
    movz x6, #3
    and x6, x17, x6
    cbnz x6, Lbad

    // __TEXT starts at file offset zero, including the mapped app header.
    add x17, x9, x17
    ldr x0, [sp, #8]
    add x1, sp, #16
    add x2, sp, #40
    add x3, sp, #56
    br x17
.endif
.endif  // !MP_CACHE_RESTART
