#!/bin/sh
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ]; then
    echo "usage: $0 OUTPUT_DIRECTORY" >&2
    exit 2
fi
cc=${CLANG:-clang}
ld=${LD64:-ld64.lld}
if [ -z "${LD64:-}" ] && ! command -v "$ld" >/dev/null 2>&1; then
    ld=lld
fi
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(CDPATH='' cd "$1" && pwd)
tmp=$(mktemp -d "$out/.chain.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
set -- -target arm64-apple-macos12.0 -c "$src/start.s"
"$cc" "$@" -o "$tmp/compact.o"
"$cc" "$@" -Wa,-defsym,MP_SPACED=1 -o "$tmp/spaced.o"
set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign -fixup_chains
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
set -- "$@" -dylib -install_name /usr/lib/dyld
"$ld" "$@" "$tmp/compact.o" -o "$tmp/compact"
"$ld" "$@" -headerpad 0x5000 "$tmp/spaced.o" -o "$tmp/spaced"
python3 -I -B "$src/fixture.py" "$tmp"
chmod 644 "$tmp/mp-chain" "$tmp/mp-chain-spaced"
mv "$tmp/mp-chain" "$tmp/mp-chain-spaced" "$out/"
