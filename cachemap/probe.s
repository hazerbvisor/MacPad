// Original plain ARM64 guest. Independent fragments, no link-time addresses.
// The bootstrap discovers both the slide and branch destination from the
// guest's checked shared-region result, not from the harness's register bank.
.text
bootstrap:
    mov x16, #294
    mov x0, sp
    svc #0x80
    b.cs failure
    cbnz x0, failure
    ldr x9, [sp]
    ldr x10, [x9, #224]       // unslid region base
    sub x11, x9, x10
    ldr x12, [x9, #128]       // unslid in-cache loader entry
    add x12, x12, x11
    br x12
failure:
    mov x0, #0
    ret

// Separate __text in the last member. Follow the index in the main file
// across a hole into another member, then update this task's private data.
restart:
    ldr w13, [x9, #448]       // image table offset in first mapping
    add x13, x9, x13
    ldr x13, [x13]            // first image, unslid
    add x13, x13, x11
    ldr w14, [x13, #12]       // MH_DYLIB
    cmp w14, #6
    b.ne mismatch
    ldrb w14, [x13, #112]     // first byte of LC_UUID in this fixture
    cmp w14, #5
    b.ne mismatch
    add x15, x9, #32, lsl #12 // 8 x 16 KiB
    ldr x0, [x15]
    add x0, x0, #2
    str x0, [x15]
    ret
mismatch:
    mov x0, #0
    ret
