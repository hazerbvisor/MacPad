"""Extract pinned MIT-licensed public stack disposal code; no guest payloads."""
import hashlib
import runpy
from pathlib import Path
import sys

gen = runpy.run_path(str(Path(__file__).with_name("generate.py")))
take = gen["take"]
if len(sys.argv) != 3:
    sys.exit("usage: blocks_reference.py LLVM_SOURCE_DIRECTORY TEMP_REFERENCE_DIRECTORY")
path, out = map(Path, sys.argv[1:])
path /= "compiler-rt/lib/BlocksRuntime"
sources = {}
for name, sha in (
    ("runtime.c", "30acfda75c053f720664cac4819455dc0060dfbc20f1cf5fb6966399c9a9e578"),
    ("Block_private.h", "e29e0f94e4b544d65c0711cb20907411bb3674b1714efcfd2a42b07ae8817992"),
):
    with (path / name).open("rb") as f:
        data = f.read(65_537)
    if len(data) > 65_536 or hashlib.sha256(data).hexdigest() != sha:
        sys.exit("wrong source reference: " + name)
    sources[name] = data.decode()
R, H = sources["runtime.c"], sources["Block_private.h"]
notice = ""
for src in (R, H):
    license = src[:src.index("*/") + 2]
    assert "Permission is hereby granted" in license
    notice += license + "\n"
(out / "blocks.c").write_text(notice +
    "/* MacPad local-only reference source excerpt, 2026-12-14. "
    "Original Apple-authored LLVM compiler-rt BlocksRuntime, "
    "2078da43e25a4623cab2d0d60decddf709aaea28. */\n" +
    take(H, "Block_private.h", "enum {\n    BLOCK_REFCOUNT_MASK", "/* Runtime support functions") +
    take(H, "Block_private.h", "enum {\n    /* See function implementation", "/* Runtime entry point called") +
    r"""
_Static_assert(sizeof(struct Block_byref_header) == 24, "wrong byref layout");
_Static_assert(__builtin_offsetof(struct Block_byref, forwarding) == 8, "wrong forwarding");
_Static_assert(__builtin_offsetof(struct Block_byref, flags) == 16, "wrong flags");
_Static_assert(BLOCK_NEEDS_FREE == (1u << 24) && BLOCK_FIELD_IS_BYREF == 8, "wrong reference ABI");

_Noreturn void macpad_block_unimplemented(const void *);
static int latching_decr_int(int *p) { macpad_block_unimplemented(p); }
static void _Block_deallocator(const void *p) { macpad_block_unimplemented(p); }
static void _Block_destroy(const void *p) { macpad_block_unimplemented(p); }
static void _Block_release_object(const void *p) { macpad_block_unimplemented(p); }
static int printf(const char *s, ...) { macpad_block_unimplemented(s); }
#define _Block_object_dispose macpad_public_block_dispose
""" +
    take(R, "runtime.c", "static void _Block_byref_release(const void *arg) {",
         "\n\n/*\n *\n * API supporting SPI") +
    take(R, "runtime.c", "void _Block_object_dispose(const void *object, const int flags) {",
         "\n\n/*\n * Debugging support:") + "\n")
