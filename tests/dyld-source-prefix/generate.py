#!/usr/bin/env python3
"""Create a temporary APSL source-prefix reference, with no shipped binaries."""
import hashlib
from pathlib import Path
import re
import sys

REVISION = "fd8d0c4d52320ebf64db34f3cb280310d905c5ae"
XNU_REVISION = "f6217f891ac0bb64f3d375211650a4c1ff8ca1ea"
CACHE_ABI = {
    "common/MachOFile.cpp": "24852b5c5371ea46bd823cd246a747506da4d207e7ebe5f26b239ce046bfc980",
    "common/MachOFile.h": "ed3669cac3a7a5280fc9321d7cbf65f40fcd57544257051cf23ae8ed1a362a97",
    "common/MachOAnalyzer.h": "0104d4ec476fea88d41e8f98583967b78303b32704ecb01feb7ee8fa3ebaa33c",
    "common/MachOLoaded.h": "0843c97fdbe6f90abc35a3998e5ce0ca3f78d49951bfc0a9f408a781395e66ca",
}
MACH_HEADER = "EXTERNAL_HEADERS/mach-o/loader.h"
MACH_HEADER_HASH = "8780a1e622375833b563f488bc820422c2fb5b8727bb8df8ceaa73ab6f0f88e3"
DIGEST = {
    "APPLE_LICENSE": "e5881019d8766c1e88a5fe1dbca4ba40c78011d41fcb18f6e9f50df60182685b",
    "dyld/dyldMain.cpp": "1d8e76dae5f2baa592b7b6a157d1f0ed04eab34c8edf0e7dc5f1bb7688e67e52",
    "dyld/dyldStartup.s": "68d62aed1781d2f87d340da45200f1209bb2427879bfdef488f23080f916f45e",
    "dyld/Tracing.cpp": "0951eb2e3499f3638348c7cb8240dbd43a3ea8effe54e1f723cf39bd8713f994",
    "dyld/Tracing.h": "b8d978cc9fdc32a6441b7257b4435dcb343db437ac9d9b396a872b01b71c2ef2",
}

def checked(root, name, digest=None, project="dyld", revision=REVISION):
    # Every caller must use exactly the published source; a candidate cannot
    # supply its own digest. No system or Mach-O files are accepted.
    with (root / name).open("rb") as f:
        blob = f.read(1_000_001)
    if len(blob) > 1_000_000 or hashlib.sha256(blob).hexdigest() != (digest or DIGEST[name]):
        raise ValueError(f"{name} does not match public {project} {revision}")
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

def notice(text, name, project="dyld", revision=REVISION):
    end = text.index("*/") + 2
    if not text.startswith("/*") or "@APPLE_LICENSE_HEADER_END@" not in text[:end]:
        raise ValueError(f"missing APSL notice: {name}")
    return (f"/* MacPad source-prefix excerpt, modified 2026-12-14. "
            f"Original: {name} at {project} {revision}. */\n"
            + text[:end] + "\n")

def cache_abi(root, xnu):
    extras = {name: checked(root, name, sha).decode("utf-8")
              for name, sha in CACHE_ABI.items()}
    checked(xnu, "APPLE_LICENSE", DIGEST["APPLE_LICENSE"], "XNU", XNU_REVISION)
    loader = checked(xnu, MACH_HEADER, MACH_HEADER_HASH, "XNU", XNU_REVISION).decode("utf-8")
    file = "common/MachOFile.cpp"
    header = "common/MachOFile.h"
    loaded = "common/MachOLoaded.h"
    analyzer = "common/MachOAnalyzer.h"
    return (
        notice(loader, MACH_HEADER, "XNU", XNU_REVISION) +
        "".join(notice(text, name) for name, text in extras.items()) +
        "using cpu_type_t = __INT32_TYPE__;\nusing cpu_subtype_t = __INT32_TYPE__;\n" +
        take(loader, MACH_HEADER, "struct mach_header {", "/* Constant for the magic field") +
        take(loader, MACH_HEADER, "#define MH_DYLIB_IN_CACHE", "/*\n * The load commands") +
        "static_assert(sizeof(mach_header) == 28);\n"
        "static_assert(__builtin_offsetof(mach_header, flags) == 24);\n"
        "static_assert(MH_DYLIB_IN_CACHE == 0x80000000u);\n"
        "namespace dyld3 {\n" +
        take(extras[header], header, "struct VIS_HIDDEN MachOFile : mach_header", "    typedef ") +
        take(extras[header], header, "    bool            inDyldCache() const;", "    bool            hasWeakDefs() const;") +
        "};\n" +
        take(extras[loaded], loaded, "struct VIS_HIDDEN MachOLoaded : public MachOFile", "\ttypedef ") +
        "};\n" +
        take(extras[analyzer], analyzer, "struct VIS_HIDDEN MachOAnalyzer : public MachOLoaded", "    // protected members") +
        "};\n" +
        take(extras[file], file, "bool MachOFile::inDyldCache() const", "bool MachOFile::isDyld() const") +
        "}\nusing dyld3::MachOAnalyzer;\n"
        "extern \"C\" [[noreturn]] void macpad_source_rebase(const MachOAnalyzer*);\n"
        "static void rebaseSelf(const MachOAnalyzer* image) { macpad_source_rebase(image); }\n"
    )

def main():
    if len(sys.argv) not in (3, 4):
        raise ValueError("usage: generate.py PINNED_DYLD_SOURCE EMPTY_TEMP_DIRECTORY [PINNED_XNU_SOURCE]")
    root, out = map(Path, sys.argv[1:3])
    if any(out.iterdir()):
        raise ValueError("generation requires an empty private directory")
    blobs = {name: checked(root, name) for name in DIGEST}
    main_name = "dyld/dyldMain.cpp"
    h_name = "dyld/Tracing.h"
    trace_name = "dyld/Tracing.cpp"
    start_name = "dyld/dyldStartup.s"
    main, trace, th = [blobs[n].decode("utf-8") for n in (main_name, trace_name, h_name)]
    with_cache = len(sys.argv) == 4
    cache = cache_abi(root, Path(sys.argv[3])) if with_cache else "struct MachOAnalyzer;\n"
    next_line = ("\n#if !TARGET_OS_EXCLAVEKIT\n    gMetrics.initalExecutionTimestamp"
                 if with_cache else "    if ( !dyldMA->inDyldCache() ) {")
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
""" + cache +
        'extern "C" [[noreturn]] void macpad_source_stop(KernelArgs*, void*, void*, uint64_t,\n'
        "                                                uint64_t, const MachOAnalyzer*);\n" +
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
             next_line) +
        '#line 1 "macpad-source-boundary"\n'
        "    macpad_source_stop(kernArgs, prevDyldMH, dyldSharedCache, launchTimestamp,\n"
        "                       initalExecutionTimestamp, dyldMA);\n"
        "}\n")

if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as e:
        sys.exit(f"source-prefix: {e}")
