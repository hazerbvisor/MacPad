#!/usr/bin/env python3
"""Create a temporary APSL source-prefix reference, with no shipped binaries."""
import hashlib
from pathlib import Path
import re
import sys

REVISION = "fd8d0c4d52320ebf64db34f3cb280310d905c5ae"
DIGEST = {
    "APPLE_LICENSE": "e5881019d8766c1e88a5fe1dbca4ba40c78011d41fcb18f6e9f50df60182685b",
    "dyld/dyldMain.cpp": "1d8e76dae5f2baa592b7b6a157d1f0ed04eab34c8edf0e7dc5f1bb7688e67e52",
    "dyld/dyldStartup.s": "68d62aed1781d2f87d340da45200f1209bb2427879bfdef488f23080f916f45e",
    "dyld/Tracing.cpp": "0951eb2e3499f3638348c7cb8240dbd43a3ea8effe54e1f723cf39bd8713f994",
    "dyld/Tracing.h": "b8d978cc9fdc32a6441b7257b4435dcb343db437ac9d9b396a872b01b71c2ef2",
}

def checked(root, name):
    # Every caller must use exactly the published source; a candidate cannot
    # supply its own digest. No system or Mach-O files are accepted.
    with (root / name).open("rb") as f:
        blob = f.read(1_000_001)
    if len(blob) > 1_000_000 or hashlib.sha256(blob).hexdigest() != DIGEST[name]:
        raise ValueError(f"{name} does not match public dyld {REVISION}")
    return blob

def take(text, name, begin, end):
    # None of the selected statements are retyped or rewritten.
    if text.count(begin) != 1:
        raise ValueError(f"ambiguous excerpt boundary in {name}")
    start = text.index(begin)
    stop = text.index(end, start + len(begin))
    return f'#line {text.count(chr(10), 0, start) + 1} "{name}"\n' + text[start:stop]

def define(text, name):
    matches = [line for line in text.splitlines()
               if re.match(rf"^#define\s+{name}\s+\S", line)]
    if len(matches) != 1:
        raise ValueError(f"missing or ambiguous definition: {name}")
    return matches[0]

def notice(text, name):
    end = text.index("*/") + 2
    if not text.startswith("/*") or "@APPLE_LICENSE_HEADER_END@" not in text[:end]:
        raise ValueError(f"missing APSL notice: {name}")
    return (f"/* MacPad source-prefix excerpt, modified 2026-12-14. "
            f"Original: {name} at dyld {REVISION}. */\n"
            + text[:end] + "\n")

def main():
    if len(sys.argv) != 3:
        raise ValueError("usage: generate.py PINNED_DYLD_SOURCE EMPTY_TEMP_DIRECTORY")
    root, out = map(Path, sys.argv[1:])
    if any(out.iterdir()):
        raise ValueError("generation requires an empty private directory")
    blobs = {name: checked(root, name) for name in DIGEST}
    main_name = "dyld/dyldMain.cpp"
    h_name = "dyld/Tracing.h"
    trace_name = "dyld/Tracing.cpp"
    start_name = "dyld/dyldStartup.s"
    main, trace, th = [blobs[n].decode("utf-8") for n in (main_name, trace_name, h_name)]
    (out / "APPLE_LICENSE").write_bytes(blobs["APPLE_LICENSE"])
    (out / "dyldStartup.s").write_bytes(blobs[start_name])
    # These two platform switches select the macOS arm64 assembler path
    # without an Apple SDK. No ABI or implementation is supplied by this header.
    (out / "TargetConditionals.h").write_text(
        "#define TARGET_OS_SIMULATOR 0\n#define TARGET_OS_EXCLAVEKIT 0\n")
    (out / "start.cpp").write_text(
        notice(main, main_name) + notice(trace, trace_name) + notice(th, h_name) +
        r"""
#include "TargetConditionals.h"
using uint64_t = __UINT64_TYPE__;
using uint32_t = __UINT32_TYPE__;
#define VIS_HIDDEN __attribute__((visibility("hidden")))
/* Constants from XNU bsd/sys/kdebug.h, f6217f89. The bootstrap
 * subclass and event selector themselves come from dyld/Tracing.h. */
#define DBG_DYLD 31
#define KDBG_CODE(c, s, n) ((((c) & 0xffu) << 24) | (((s) & 0xffu) << 16) | (((n) & 0x3fffu) << 2))
extern "C" uint64_t mach_continuous_time();
extern "C" bool kdebug_is_enabled(uint32_t);
extern "C" int kdebug_trace(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t);
extern "C" uint64_t kdebug_trace_string(uint32_t, uint64_t, const char*);
struct KernelArgs;
struct MachOAnalyzer;
extern "C" [[noreturn]] void macpad_source_stop(KernelArgs*, void*, void*, uint64_t,
                                                uint64_t, const MachOAnalyzer*);
""" +
        define(th, "DBG_DYLD_INTERNAL_SUBCLASS") + "\n" +
        define(th, "DBG_DYLD_TIMING_BOOTSTRAP_START") + "\n" +
        "namespace dyld3 {\n" +
        take(th, h_name, "enum class DyldTimingBuildClosure", "// Flags for DBG_DYLD_TIMING_LAUNCH_EXECUTABLE") +
        take(th, h_name, "struct VIS_HIDDEN kt_arg", "class VIS_HIDDEN ScopedTimer") +
        take(trace, trace_name, "VIS_HIDDEN\nvoid kdebug_trace_dyld_marker",
             "VIS_HIDDEN\nuint64_t kdebug_trace_dyld_duration_start") +
        "}\n" +
        take(main, main_name, "static const MachOAnalyzer* getDyldMH()", "#endif // !TARGET_OS_SIMULATOR") +
        take(main, main_name, "__attribute__ ((no_stack_protector))\nvoid start(",
             "    if ( !dyldMA->inDyldCache() ) {") +
        '#line 1 "macpad-source-boundary"\n'
        "    macpad_source_stop(kernArgs, prevDyldMH, dyldSharedCache, launchTimestamp,\n"
        "                       initalExecutionTimestamp, dyldMA);\n"
        "}\n")

if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as e:
        sys.exit(f"source-prefix: {e}")
