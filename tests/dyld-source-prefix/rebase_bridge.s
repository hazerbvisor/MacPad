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
    .inst 0
