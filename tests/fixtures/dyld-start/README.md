# Original ARM64 startup fixture

From the repository root, with Clang, LLVM LLD and Python 3 on PATH:

```sh
sh tests/fixtures/dyld-start/build.sh build/dyld-start
python3 tests/fixtures/dyld-start/fixture.py --check-rejections build/dyld-start/mp-dyld
llvm-objdump --macho --private-headers --disassemble build/dyld-start/mp-dyld
make test-loader-entry
```

Set `CLANG` and `LD64` for alternate tool paths. The inspection step checks
the envelope, including 32 negative cases, not the program's behavior.
The [entry test](../../loaderentry/main.c) exercises the guest program.
Never run the generated file as a host program.

LLD 21 warns that `-dylinker` is unimplemented and emits an executable
instead. We link [our assembly](start.s) as an SDK-free, import-free
ARM64 dylib. [fixture.py](fixture.py) checks the linked `_mp_start` symbol
and rejects dependencies or fixups. It replaces only the header and command
area before offset `0x400`. The linked instructions and unused `__LINKEDIT`
payload stay byte-identical. This is a **test-only MH_DYLINKER envelope**,
not a system loader. The string `/usr/lib/dyld` is an ID, never a file to open.

The five commands describe two segments, the build version, the ID and an
`LC_UNIXTHREAD` ARM64 state (flavor 6, count 68). Only its unslid PC is
nonzero. At guest slide `0x300000000` the first instruction is at
`0x300000400`. The harness supplies a private 16-byte-aligned SP, poisons
X0–X3 and uses X30=0 as the test exit sentinel. The probe checks the main
header magic and reads the following guest words starting at SP:

```text
header, 2, &"mp-probe", &"7", NULL,
&"MACPAD_PROBE=1", NULL, &"executable_path=/mp-probe", NULL
```

Every string check includes the NUL. Success returns 42 with SP unchanged.
Readable mismatches return 64. An unmapped header or string access faults
in the interpreter. This entry test does not resolve symbols, call the
app, access an Apple cache, run live JIT, or boot macOS.
