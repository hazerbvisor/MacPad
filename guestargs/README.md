# SP-only ARM64 startup probe

Run `sh guestargs/test.sh` with a C11 compiler. For an independent encoding
check, run `sh guestargs/test.sh --assemble` with Clang and llvm-objcopy
on PATH (or set `CLANG` and `OBJCOPY`). No guest code runs as a host program.

The original [probe](probe.s) starts at guest `0x300000100` with X0–X3
poisoned, X30 zero, and SP at `0x700001fb0` in the 8 KiB synthetic stack.
It requires the [fixture frame](../startup/README.md) with the executable
header address `0x100000000`, mapped magic `0xfeedfacf`, argc 2, the exact
two string addresses and bytes, and all three vector terminators. It returns
42 on success or 64 on a readable malformed frame. Missing memory and
misaligned SP fault in the mapped CPU instead.

The test flips each of 67 meaningful frame bytes and four magic bytes in
isolation. The direct interpreter and a block observer that always declines
must agree; only the interpreter executes the guest instructions. The
standalone probe does not run a constructor, launch an app or load dyld.

## Constructor handoff variant

`mp_guestargs_handoff_text` shares the same frame checks. Instead of returning
42 itself, it reads a frozen descriptor at `0x300000000`: four little-endian
64-bit words holding version 1, the executable header, the constructor PC and
the application entry PC. The host must validate these targets against their
respective sealed guest text mappings before starting execution. The guest
checks the version and header and rejects zero targets. It calls the
constructor, restores SP and X30, derives X0–X3 from the initial frame and
tail-branches to the app. The unit test uses tiny original constructor and
app stubs. The 64-step unit budget is not a budget for general guest apps.
Neither variant resolves imports or reads a system image.

## Variable process-entry vectors

[mp_entry_decode](mp_entry.h) checks a stable, private copy of an ARM64
dynamic-loader entry stack without treating guest addresses as host pointers.
It derives the vector addresses and string byte counts without using offsets
from the builder. It does not load an image, validate a program's identity or
turn every `LC_UNIXTHREAD` command into a dynamic process.

```c
uint8_t stack[8192];
const uint64_t base = UINT64_C(0x700000000), header = UINT64_C(0x100000000);
const char *const argv[] = {"mp-probe", "7", NULL};
const char *const envp[] = {"LANG=C", NULL};
const char *const apple[] = {"executable_path=/mp-probe", NULL};
mp_startup_t s;
mp_entry_t frame;
if (!mp_startup_build(stack, sizeof stack, base, header, argv, envp, apple, &s) ||
    !mp_entry_decode(stack, sizeof stack, base, s.sp, header, &frame))
    return 1;
/* Map this same snapshot, start the first loader at its checked PC with
 * SP = frame.args.sp. Do not preload X0-X3 with the later C arguments. */
```

In this example, header and argc occupy SP+0 and SP+8. The three vectors
start at +16, +40 and +56, with NULL slots at +32, +48 and +64. String
storage begins at +72. This is **not** the empty-vector contract of the
original probe above.

The order follows Apple's [KernelArgs](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/DyldProcessConfig.h#L116-L139)
and [ARM64 start](https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L23-L85).
[XNU's path area](https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_exec.c#L5404-L5462)
can precede the other strings, so the decoder accepts padding and reordered
storage. The 16-byte **incoming** SP alignment, 256 bytes of headroom,
nonempty program name, distinct nonoverlapping strings, 32 entries per
vector, 256 bytes per string including NUL and 64 KiB maximum stack are
MacPad fixture rules, not general Darwin limits. In particular, Apple's
ARM64 startup saves the original SP and aligns the working SP itself.
For that initial transition only, `mp_entry_decode_kernel` allows an 8-byte
aligned pointer before guest alignment; it retains all other bounds and
string checks. See the [isolated entry proof](../entryproof/README.md).
The caller supplies the expected executable header from an independently
validated mapping, not from the bytes being checked. Revalidate after any
stack change. Rejection leaves the output unchanged.
