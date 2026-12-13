# Mapped ARM64 fixture images

These are ordinary, private data buffers. RX, RW and R are guest access
labels enforced by checked callbacks, never host executable mappings.
Use only MacPad's original test images. Neither a UUID nor a successful
open authenticates input or admits an operating system for execution.

`mp_image_open` remains the default. Instruction fetch always requires
`mp_image_seal` on this path. A standalone loader opened this way can
have only its original text and link-edit segments, without chained fixups
or a UUID. The [metadata preflight](../tools/README.md) compares against
that **default** profile, not the special test below.

## Opt-in bootstrap fixture

`mp_image_open_bootstrap` requires an ARM64_ALL, thin `MH_DYLINKER` with
one nonzero `LC_UUID`, one `LC_DYLD_CHAINED_FIXUPS` span inside `__LINKEDIT`,
the existing macOS version, linker identity and thread-entry commands,
and exactly these four segments in order:

| Guest segment | Before seal | After seal | Section |
| --- | --- | --- | --- |
| `__TEXT` | RX | RX | `__text` |
| `__DATA_CONST` with [SG_READ_ONLY](https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h#L381) | RW | R | `__const` |
| `__DATA` | RW | RW | `__data` |
| `__LINKEDIT` | R | R | none |

Only the file-backed code section is fetchable. Only complete stores
inside a declared writable data section succeed. Sealing drops both the
current and maximum write labels of the const segment permanently.
Separate opens at the same slide have separate storage. Close each once
finished and invalidate any address-space cache before reusing addresses.

The mapper validates the **extent**, not the contents, of the chain span;
opening does not perform rebasing or check the encoded pointers. Only the
trusted fixture harness can select this profile. The distinction between
self-rebasing and later data protection follows the [published dyld
startup sequence](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/dyldMain.cpp#L1166-L1194).
This is not Apple's dyld, arm64e support, a system cache loader or an iPad test.

Run `sh image/test.sh` for the in-memory permission and isolation cases.
`make test-rebase-entry` uses the linked original probe at two slides and
checks the negative case where sealing precedes the attempted store.
