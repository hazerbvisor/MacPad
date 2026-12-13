# Private dylib probe

From the repository root, with Clang and LLVM LLD on PATH:

```sh
sh fixtures/dynamic/build.sh build/dynamic
```

Set `CLANG` to the Clang executable and `LD64` to `ld64.lld` or `lld` if needed.
Use LLVM LLD on both macOS and Linux: the test deliberately has no SDK,
libSystem, or other Apple library dependency. The build produces two real
ARM64 Mach-O images from the assembly sources, not a hand-encoded header.
Keep these generated files under `build/`. They are **guest test data**;
do not launch them as host processes.

- `mp-probe` has an `LC_MAIN` entry and one `LC_LOAD_DYLIB` dependency,
  `@executable_path/libMacPadProbe.dylib`. The entry receives argc in X0,
  a guest pointer to argv in X1, and a writable 16-byte-aligned stack.
  Pass `{"mp-probe", "7", NULL}`. An incorrect argc, missing second
  argument, incorrect second string or missing null sentinel returns 64
  when the containing guest memory is readable.
- `libMacPadProbe.dylib` has a rebased `__mod_init_func` pointer. Run
  its initializer once before the entry. The exported `_mp_accumulate`
  checks that the counter is exactly one; otherwise it returns 65.
- The executable calls the export indirectly via a non-lazy GOT binding.
  Its input is the parsed digit, not an address. The result is **42**
  (7 + 35). Missing the dylib must instead fail at load time with the
  dependency name, not return a substitute value.

To inspect the executable's binding and the library's initializer independently:

```sh
llvm-objdump --macho --dylibs-used --bind --rebase --exports-trie \
    build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
```

This tests one small classic dyld-info binding contract. It does not run
Apple's dyld, use a shared cache or prove system application compatibility.
