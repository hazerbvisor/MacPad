// Private reference guest only; none of these adapters is shipped dyld/libsyscall.
.text
.globl _mach_continuous_time
_mach_continuous_time:
    // Use the repository's original restricted virtual commpage fallback.
    .include "clockpage/probe.s"

.globl _kdebug_is_enabled
_kdebug_is_enabled:
    movz x9, #0xc000
    movk x9, #0xffff, lsl #16
    movk x9, #0xf, lsl #32
    ldr w0, [x9, #0x100]
    and w0, w0, #1
    ret

.globl _kdebug_trace
_kdebug_trace:
    movz x9, #0xc000
    movk x9, #0xffff, lsl #16
    movk x9, #0xf, lsl #32
    ldr w10, [x9, #0x100]
    tbz w10, #0, Ldisabled
    movz w16, #179
    svc #0x80
    ret
Ldisabled:
    mov w0, #0
    ret

.globl _kdebug_trace_string
_kdebug_trace_string:
    mov w16, #0x4d51     // A string path is outside this proof. Never resume.
    svc #0x80
    .inst 0

.globl _macpad_source_stop
_macpad_source_stop:
    mov w16, #0x4d50     // Test-only marker, not a Darwin service.
    svc #0x80
    .inst 0

.globl _macpad_source_rebase
_macpad_source_rebase:
    mov w16, #0x4d52     // First unimplemented rebase boundary. Never resume.
    svc #0x80
    .inst 0
