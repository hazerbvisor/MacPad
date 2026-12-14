"""Build a private reference of the actual published rebase precondition."""
import runpy
from pathlib import Path
import sys

gen = runpy.run_path(str(Path(__file__).with_name("generate.py")))
checked, take, define, notice = [gen[n] for n in ("checked", "take", "define", "notice")]
if len(sys.argv) != 4:
    sys.exit("usage: rebase_reference.py TEMP_PREFIX_DIR PINNED_DYLD_SOURCE PINNED_XNU_SOURCE")
out, p, x = map(Path, sys.argv[1:])
impl, main, header = "common/MachOFile.cpp", "dyld/dyldMain.cpp", gen["MACH_HEADER"]
diag, diagh, array = "common/Diagnostics.cpp", "common/Diagnostics.h", "common/Array.h"
M = checked(p, impl, gen["CACHE_ABI"][impl]).decode()
S = checked(p, main).decode()
X = checked(x, header, gen["MACH_HEADER_HASH"], "XNU", gen["XNU_REVISION"]).decode()
D = checked(p, diag, "a05b220b84415fe217db16f330fc54cde464f3f21b929864885a1a758a843458").decode()
H = checked(p, diagh, "8d5d1b56b70627838d0e14344596a118034ceeeccd7f7ad7da0474e8cdd1f1bf").decode()
A = checked(p, array, "35754a0c472effdb37208bea1a2b670c761af0471b74a767c2dc8bcf03356f26").decode()
pfx = (out / "start.cpp").read_text()
# The prefix came from generate.py in the same private temporary directory.
# Reconstruct only the needed class declarations; the function bodies below
# are copied by checked byte ranges, not rewritten for the interpreter.
prefix = pfx[:pfx.index("namespace dyld3 {\n")]
if "struct mach_header {" not in prefix:
    sys.exit("cache-mode prefix is required for this reference")

tail = pfx[pfx.index("extern \"C\" [[noreturn]] void macpad_source_stop"):]
(out / "rebase.cpp").write_text(
    prefix + notice(D, diag) + notice(H, diagh) + notice(A, array) +
    r"""
using uintptr_t = __UINTPTR_TYPE__;
using intptr_t = __INTPTR_TYPE__;
using vm_address_t = uintptr_t;
using vm_size_t = uintptr_t;
#define SUPPORT_ARCH_arm64e 0
#define __ptrauth_dyld_diag
#define assert(x) ((x) ? (void)0 : macpad_assert_reject())
extern "C" [[noreturn]] void macpad_assert_reject();
extern "C" [[noreturn]] void macpad_missing_dependency(const void*);
extern "C" [[noreturn]] void macpad_source_slide_boundary(const void*);
extern "C" unsigned mach_task_self();
extern "C" int vm_deallocate(unsigned, vm_address_t, vm_size_t);
struct dyld_chained_starts_in_image;
""" +
    take(X, header, "struct mach_header_64 {", "/* Constant for the magic field of the mach_header_64") +
    take(X, header, "struct load_command {", "\n/* Constants for the cmd field") +
    "\n".join(define(X, n) for n in ["MH_MAGIC", "MH_MAGIC_64", "MH_CIGAM", "MH_CIGAM_64",
                                      "LC_REQ_DYLD", "LC_DYLD_CHAINED_FIXUPS"]) + "\n" +
    "class VIS_HIDDEN Diagnostics { public:\n"
    "    Diagnostics();\n    ~Diagnostics();\n"
    "    void error(const char*, ...);\n    void clearError();\n    void assertNoError() const;\n"
    "private:\n" +
    take(H, diagh, "    char* __ptrauth_dyld_diag _buffer", "#endif\n#if BUILDING_CACHE_BUILDER") +
    "};\nnamespace dyld3 {\n" +
    take(A, array, "template <typename T>\nclass VIS_HIDDEN Array\n{", "                    Array(T* storage") +
    take(A, array, "protected:\n    T*          _elements;", "// If an Array<>.") +
    r"""
struct VIS_HIDDEN MachOFile : mach_header {
    bool hasMachOBigEndianMagic() const;
    bool hasLoadCommand(uint32_t) const;
    bool hasChainedFixups() const;
    bool inDyldCache() const;
    void forEachLoadCommand(Diagnostics&, void (^)(const load_command*, bool&)) const;
};
struct VIS_HIDDEN MachOLoaded : public MachOFile {
    intptr_t getSlide() const;
    void fixupAllChainedFixups(Diagnostics&, const dyld_chained_starts_in_image*, uintptr_t,
                               Array<const void*>, void (^)(void*, void*)) const;
};
struct VIS_HIDDEN MachOAnalyzer : public MachOLoaded {
    void withChainStarts(Diagnostics&, uint64_t, void (^)(const dyld_chained_starts_in_image*)) const;
};
}
using namespace dyld3;
""" +
    take(M, impl, "bool MachOFile::inDyldCache() const", "bool MachOFile::isDyld() const") +
    take(M, impl, "bool MachOFile::hasMachOBigEndianMagic() const", "void MachOFile::removeLoadCommand") +
    take(M, impl, "bool MachOFile::hasLoadCommand(uint32_t cmdNum) const", "bool MachOFile::hasChainedFixupsLoadCommand") +
    take(D, diag, "Diagnostics::Diagnostics()\n{", "Diagnostics::Diagnostics(Diagnostics&& other)") +
    take(D, diag, "Diagnostics::~Diagnostics()\n{", "void Diagnostics::error(") +
    take(D, diag, "void Diagnostics::clearError()", "void Diagnostics::assertNoError() const") +
    r"""
// No model is claiming anything about the unexecuted dependencies. Each
// stops if the guest actually reaches it.
void Diagnostics::error(const char*, ...) { macpad_missing_dependency(this); }
void Diagnostics::assertNoError() const { macpad_missing_dependency(this); }
intptr_t MachOLoaded::getSlide() const { macpad_source_slide_boundary(this); }
void MachOLoaded::fixupAllChainedFixups(Diagnostics&, const dyld_chained_starts_in_image*, uintptr_t,
                                       Array<const void*>, void (^)(void*, void*)) const
{ macpad_missing_dependency(this); }
void MachOAnalyzer::withChainStarts(Diagnostics&, uint64_t, void (^)(const dyld_chained_starts_in_image*)) const
{ macpad_missing_dependency(this); }
""" +
    take(S, main, "static void rebaseSelf(const MachOAnalyzer* dyldMA)", "#if !TARGET_OS_EXCLAVEKIT") +
    tail)
