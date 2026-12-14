// SDK-free original input. No dyld, SDK or other binary is linked in.
// Alignment keeps the two-instruction target at image offset 0x1000.
.text
.p2align 12
.globl _main
_main:
    mov w0, #42
    ret

// Emit real linker relocations, not pre-encoded chained pointers.
.data
.p2align 3
.globl _auth, _plain
_auth:
    .quad _main@AUTH(ia, 0x1234, addr)
_plain:
    .quad _main
