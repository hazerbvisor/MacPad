#!/bin/sh
# Assemble and link our own guest inputs. Never launch them on the host.
set -eu
if [ "$#" -lt 1 ] || [ -z "$1" ] || [ "$1" = --chained ] || [ "$#" -gt 2 ] ||
   { [ "$#" -eq 2 ] && [ "$2" != --chained ]; }; then
    printf 'usage: %s OUTPUT_DIRECTORY [--chained]\n' "$0" >&2
    exit 2
fi

platform=11.0
fixups=-no_fixup_chains
if [ "$#" -eq 2 ]; then
    platform=12.0
    fixups=-fixup_chains
fi

cc=${CLANG:-clang}
ld=${LD64:-ld64.lld}
if [ -z "${LD64:-}" ] && ! command -v "$ld" >/dev/null 2>&1; then
    ld=lld
fi
if ! command -v "$cc" >/dev/null 2>&1 || ! command -v "$ld" >/dev/null 2>&1; then
    echo 'Dynamic fixtures require Clang and LLVM LLD (set CLANG and LD64).' >&2
    exit 1
fi

src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(CDPATH='' cd "$1" && pwd)
tmp=$(mktemp -d "$out/.build.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
set -- -target "arm64-apple-macos$platform"
"$cc" "$@" -c "$src/main.s" -o "$tmp/main.o"
if [ "$fixups" = -fixup_chains ]; then
    set -- "$@" -Wa,-defsym,MP_CHAINED=1
fi
"$cc" "$@" -c "$src/probe.s" -o "$tmp/probe.o"

# Same non-lazy import and initializer, two encodings. The classic mode
# keeps its macOS 11 deployment target and original linker arguments.
set -- -arch arm64 -platform_version macos "$platform" "$platform" "$fixups"
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
"$ld" "$@" -dylib -install_name @executable_path/libMacPadProbe.dylib \
    "$tmp/probe.o" -o "$tmp/libMacPadProbe.dylib"
"$ld" "$@" -e _main "$tmp/main.o" "$tmp/libMacPadProbe.dylib" -o "$tmp/mp-probe"
mv "$tmp/libMacPadProbe.dylib" "$tmp/mp-probe" "$out/"
