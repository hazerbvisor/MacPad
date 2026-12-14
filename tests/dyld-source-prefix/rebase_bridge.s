// This assembly marks unavailable dependencies; never emulates a return.
.const
.p2align 3
.globl __NSConcreteStackBlock
__NSConcreteStackBlock:
    .quad 0
.text

.globl _macpad_assert_reject
_macpad_assert_reject:
    mov w16, #0x4d60
    svc #0x80
    .inst 0

.globl _macpad_missing_dependency
_macpad_missing_dependency:
    mov w16, #0x4d61
    svc #0x80
    .inst 0

.globl _macpad_source_slide_boundary
_macpad_source_slide_boundary:
    mov w16, #0x4d66
    svc #0x80
    .inst 0

.globl _mach_task_self
_mach_task_self:
.globl _vm_deallocate
_vm_deallocate:
    mov w16, #0x4d62
    svc #0x80
    .inst 0

.globl __Block_object_assign
__Block_object_assign:
    mov w16, #0x4d63
    svc #0x80
    .inst 0

.globl __Block_object_dispose
__Block_object_dispose:
    mov w16, #0x4d64
    svc #0x80
.ifdef MP_SOURCE_BLOCKS_STACK
    b _macpad_public_block_dispose
.else
    .inst 0
.endif

.ifdef MP_SOURCE_BLOCKS_STACK
.globl _macpad_block_unimplemented
_macpad_block_unimplemented:
    mov w16, #0x4d65
    svc #0x80
    .inst 0
.endif
