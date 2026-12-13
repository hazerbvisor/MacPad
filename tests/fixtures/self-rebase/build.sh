#!/bin/sh
# Build a guest-only loader fixture. No Mac SDK, system image or signing.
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
tmp=$(mktemp -d "$out/.rebase.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
"$cc" -target arm64-apple-macos12.0 -c "$src/start.s" -o "$tmp/start.o"
set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign -fixup_chains
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
"$ld" "$@" -dylib -install_name /usr/lib/dyld "$tmp/start.o" -o "$tmp/seed"
python3 -I -B "$src/fixture.py" "$tmp/seed" "$tmp/mp-rebase"
chmod 644 "$tmp/mp-rebase"
mv "$tmp/mp-rebase" "$out/"
