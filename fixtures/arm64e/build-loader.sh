#!/bin/sh
# Observe the installed Apple linker on one self-authored input. Do not run it.
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ]; then
    echo "usage: $0 OUTPUT_DIRECTORY" >&2
    exit 2
fi

if [ -z "${APPLE_LD:-}" ] && ! command -v xcrun >/dev/null 2>&1; then
    echo 'SKIP: no Xcode linker selected'
    exit 0
fi
ld=${APPLE_LD:-$(xcrun --find ld)}
if [ -z "${LLVM_MC:-}" ]; then
    cc=${CLANG:-$(xcrun --find clang)}
fi
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(CDPATH='' cd "$1" && pwd)
tmp=$(mktemp -d "$out/.build-loader.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT

if [ -n "${LLVM_MC:-}" ]; then
    "$LLVM_MC" -triple=arm64e-apple-macos12.0 -filetype=obj "$src/main.s" -o "$tmp/main.o"
else
    "$cc" -target arm64e-apple-macos12.0 -c "$src/main.s" -o "$tmp/main.o"
fi

set -- -arch arm64e -platform_version macos 12.0 12.0 \
    -dylinker -dylinker_install_name /usr/lib/dyld -e _main -fixup_chains
if [ "${MACPAD_LD_CLASSIC:-0}" = 1 ]; then
    set -- -ld_classic "$@"
fi

result=0
"$ld" "$@" "$tmp/main.o" -o "$tmp/mp-arm64e-loader" >"$tmp/ld.log" 2>&1 || result=$?
cat "$tmp/ld.log"
if grep -Eiq '(-dylinker|-ld_classic|-fixup_chains).*(not (yet )?(supported|implemented)|no longer supported)|((unsupported|unknown|unrecognized) option|unknown argument|unknown option:)[^[:alnum:]]*(-dylinker|-ld_classic|-fixup_chains)' "$tmp/ld.log"; then
    echo 'SKIP: selected linker explicitly lacks the requested dylinker mode'
    exit 0
fi
[ "$result" -eq 0 ] || exit "$result"
python3 -I -B "$src/check-loader.py" "$tmp/mp-arm64e-loader"
mv "$tmp/mp-arm64e-loader" "$out/mp-arm64e-loader"
