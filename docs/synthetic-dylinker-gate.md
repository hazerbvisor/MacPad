# Synthetic first-loader handoff

**Original fixture with acceptance criteria, not a macOS boot claim.** Use only the two
[locally built probe images](../fixtures/dynamic/README.md) and one MacPad-authored
ARM64 stub. The marker in the executable must never trigger a filesystem lookup.

## What this implements and what is missing

[mp_image_open](../image/mp_image.c) already requires one bounded
`LC_LOAD_DYLINKER` string equal to `/usr/lib/dyld` in an executable, and none in
a dylib. A separate [mapped loader-entry test](../tests/loaderentry/README.md)
admits an original, constrained `MH_DYLINKER` with `LC_ID_DYLINKER` and
`LC_UNIXTHREAD`; this document covers the earlier ROM fixture instead. The separate
[small synthetic reader](../loader/mp_macho.c) is not the linked-image parser.
The [linked test](../tests/dynamic/main.c) prepares the argument frame,
validates it with the original stack probe, links and seals both images, then
starts the synthetic loader. In the positive case guest instructions check
their read-only descriptor, call the constructor and tail-branch to `LC_MAIN`
with arguments loaded from SP. Separate direct entries remain as negative
controls. Checking the system loader name is still not entering Apple's dyld.

Apple's [Mach-O declarations][names] distinguish naming a linker from the
linker's own identity. [XNU selects the linker's entry][entry] for the initial
thread and [pushes the main executable's header address][header] onto the
prepared stack. [ARM64 startup][start] consumes this original SP before the
[later call to the application][app]. This fixture tests those two distinct
entry conventions, **not** XNU's image selection, dyld's linking or its ABI
beyond this argument shape.

## Fixture contract v1

One fresh, fixed guest map per run. All ranges are half-open; all addresses are
guest integers. No raw host pointers, host execution or externally supplied stub.

| Role | Expected base after slide | Access and source |
| --- | --- | --- |
| App | `0x100000000` (slide 0) | Thin `MH_EXECUTE`; header here, entry from checked `LC_MAIN`. Leave `__PAGEZERO` unmapped. |
| Library | `0x200000000` (preferred 0) | Thin `MH_DYLIB`, only `@executable_path/libMacPadProbe.dylib`. Exactly one initializer. |
| First loader | `0x300000000` | 4096-byte private guest ROM, no writes. Read-only descriptor at +0; only the actual aligned stub bytes starting at +0x100 are fetchable. |
| Stack | `0x700000000` | 8192 bytes, read/write, never fetchable. Exclusive end `0x700002000`. |

1. Compare each image to the independent row above. Check the 32-byte header
   before inspecting little-endian CPU type `0x0100000c` and **raw** subtype
   `0` ([ARM64_ALL][subtype]). Reject V8, arm64e and capability bits, not just
   other architectures. Require matching classic or matching chained fixtures.
   Limit each file and total mapped segment bytes per image to 4 MiB each,
   at most 16 segments per image. Check slide, end and overlap for **every**
   mapped segment against both reserved ranges and the other image. Never
   validate only the base. Reject W+X.
2. Host-link once and seal both images. Require the initializer table to be
   read-only. Decode one relocated little-endian u64 pointer (classic) or add
   one u32 offset to the library base with overflow checking (chained).
   Both constructor and app entry must be 4-byte aligned and fetchable as
   whole instructions inside the **correct owner's** sealed `__text`.
3. Freeze a private descriptor of four little-endian u64 words at ROM offsets
   0, 8, 16, 24: contract version 1, app header, constructor PC, app entry PC.
   Derive these from the validated map, never from guest arguments. The ROM
   contains no Mach-O header. Leave gaps and unused bytes inaccessible.
4. Build the [initial frame](../startup/README.md) with `["mp-probe", "7"]` and
   empty environment and apple vectors. Expected SP is `0x700001fb0`.
   Relative offsets 0 and 8 hold the app header and argc=2. At +16 and +24
   are pointers to the NUL-terminated strings at +56 and +65. Slots +32,
   +40 and +48 are zero. This deliberately omits real system parameters.
5. Start at **PC `0x300000100`**, SP above, X30=0 (fixture exit sentinel),
   X0–X3 poisoned. The guest must check the frame, app header and sentinels
   from SP, call the constructor once, then restore SP and X30. Derive
   X0–X3 = `2, SP+16, SP+40, SP+48` from the frame and tail-branch to the app.
   The host must not restart the CPU or preload these registers mid-run.

## Proof and rejection cases

| Observation | Proves | Does not prove |
| --- | --- | --- |
| Existing linked test returns 42 only after one initializer | Host linker and direct guest call paths agree | First execution entered a loader |
| Standalone guest stack reader accepts the frame | Guest code can consume SP, independent of argument registers | Constructor ran or app was reached |
| Proposed single-run trace: stub → constructor → stub → app → private export → app, exit 42, original SP and X30 restored | Synthetic guest dispatch for that exact pair | Real dyld, shared cache, launchd, desktop, live JIT or iPad execution |

Require both fixture formats. Bound the run to 1024 retired instructions.
Record transitions at executed PCs, not speculative fetches. Check the
constructor count and actual app-entry registers, not just the final integer.
Mutate one thing per run: wrong CPU/subtype/base, second or malformed linker
command, overlapping stack/ROM, writable initializer, or target in padding
must reject before dispatch. A corrupt terminator or unmapped argument must
produce a guest rejection or bounded fault. Never count an early return of
42 as a complete trace.

Report stage, role, reason, and expected/observed numeric values when known
(e.g. `library: subtype expected=0x0 observed=0x2`). Include a role-relative
PC for guest faults. The current image API returns a boolean; do not infer
a specific reason from it alone. Drop the whole map and invalidate any cached
translations before reusing its addresses. See the [separate real-loader
criteria](guest-loader-checklist.md) for what remains unverified.

[names]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/EXTERNAL_HEADERS/mach-o/loader.h#L731-L745
[entry]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/mach_loader.c#L3070-L3083
[header]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/bsd/kern/kern_exec.c#L1825-L1831
[start]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldStartup.s#L23-L85
[app]: https://github.com/apple-oss-distributions/dyld/blob/fd8d0c4d52320ebf64db34f3cb280310d905c5ae/dyld/dyldMain.cpp#L1340-L1353
[subtype]: https://github.com/apple-oss-distributions/xnu/blob/f6217f891ac0bb64f3d375211650a4c1ff8ca1ea/osfmk/mach/machine.h#L359-L367
