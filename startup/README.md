# ARM64 guest argument frame

A kernel handing off to the dynamic loader and a loader calling a program's
`LC_MAIN` entry point are different events. The former provides an initial
stack containing the executable's Mach header address, an argument count and
three terminated pointer vectors. The latter calls a function with the count
and the addresses of those vectors as arguments. See Apple's
[KernelArgs](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/DyldProcessConfig.h#L116-L139),
[process stack layout](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_exec.c#L5404-L5462)
and [appMain call](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/dyldMain.cpp#L1340-L1354).

`mp_startup_build` packs a private, little-endian fixture stack. To exercise
the C entry convention after fixture linking, use the returned fields:

```c
uint8_t stack[4096];
const char *const arguments[] = {"mp-probe", "7", NULL};
mp_startup_t args;
if (!mp_startup_build(stack, sizeof stack, UINT64_C(0x7fff00000000),
                      UINT64_C(0x100000000), arguments, NULL, NULL, &args))
    return 1;
/* Map stack at the guest base above as read/write, not executable. */
cpu.sp = args.sp;
cpu.x[0] = args.argc;
cpu.x[1] = args.argv;
cpu.x[2] = args.envp;
cpu.x[3] = args.apple;
```

In this example SP is 80 bytes below the stack's exclusive end. The following
offsets are relative to SP. Each pointer is a **guest** address.

| Offset | Value |
| ---: | --- |
| 0 | 0x100000000 (executable header) |
| 8 | 2 |
| 16, 24 | SP + 56, SP + 65 |
| 32, 40, 48 | null terminators for argv, envp and apple |
| 56, 65 | NUL-terminated strings `mp-probe` and `7` |

The fixture reuses the aligned frame address as the initial function SP;
it does not reproduce dyld's own call frames. Empty envp and apple vectors
still point to a null slot. The caller supplies all strings, not the host
environment. The helper verifies bounded vector shape and size, not string
semantics or the executable mapping. It neither loads dyld nor creates TLS,
system metadata, or a runnable macOS process.

Run `sh startup/test.sh`. The boundary checks include a short stack, an
unterminated vector and string, a wrapping guest range, and an overlapping
header. Any failure leaves both output buffers unchanged.
