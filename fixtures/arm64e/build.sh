#!/bin/sh
# Link only our self-authored inputs. Never execute the resulting guest.
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ]; then
    echo "usage: $0 OUTPUT_DIRECTORY" >&2
    exit 2
fi
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(CDPATH='' cd "$1" && pwd)
tmp=$(mktemp -d "$out/.build.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT

if [ -n "${LLVM_MC:-}" ]; then
    "$LLVM_MC" -triple=arm64e-apple-macos12.0 -filetype=obj "$src/main.s" -o "$tmp/main.o"
else
    "${CLANG:-clang}" -target arm64e-apple-macos12.0 -c "$src/main.s" -o "$tmp/main.o"
fi
ld=${LD64:-ld64.lld}
set -- -arch arm64e -platform_version macos 12.0 12.0 -fixup_chains -e _main
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
if ! "$ld" "$@" "$tmp/main.o" -o "$tmp/mp-arm64e"; then
    echo 'ARM64e fixture needs LLVM LLD with llvm-project#234002 (tested with LLVM 24).' >&2
    exit 1
fi
set -- --check-rejections
if [ -n "${LLVM_OBJDUMP:-}" ]; then
    "$LLVM_OBJDUMP" --macho --chained-fixups --dyld-info "$tmp/mp-arm64e" > "$tmp/dump"
    set -- "$@" --dump "$tmp/dump"
fi
python3 -I -B "$src/check.py" "$@" "$tmp/mp-arm64e"
mv "$tmp/mp-arm64e" "$out/mp-arm64e"
