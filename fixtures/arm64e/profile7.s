// Source-defined counterpart to the seven-segment metadata profile.
// The linker builds all load commands and fixup words.

.text
.p2align 12
.globl _main
_main:
    mov w0, #42
    ret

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
