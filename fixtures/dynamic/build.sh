#!/bin/sh
# Assemble and link our own guest inputs. Never launch them on the host.
set -eu
if [ "$#" != 1 ] || [ -z "$1" ]; then
    printf 'usage: %s OUTPUT_DIRECTORY\n' "$0" >&2
    exit 2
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
for name in main probe; do
    "$cc" -target arm64-apple-macos11.0 -c "$src/$name.s" -o "$tmp/$name.o"
done

# Only non-lazy imports, no SDK, C runtime, or host symbols. Keep the
# classic opcode streams so constructor rebases and GOT binds are testable.
set -- -arch arm64 -platform_version macos 11.0 11.0 -no_fixup_chains
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
"$ld" "$@" -dylib -install_name @executable_path/libMacPadProbe.dylib \
    "$tmp/probe.o" -o "$tmp/libMacPadProbe.dylib"
"$ld" "$@" -e _main "$tmp/main.o" "$tmp/libMacPadProbe.dylib" -o "$tmp/mp-probe"
mv "$tmp/libMacPadProbe.dylib" "$tmp/mp-probe" "$out/"
