#!/bin/sh
# Build a private file for the guest-only interpreter. Never launch it.
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || [ -z "$1" ] ||
   [ "$1" = --transfer ] || [ "$1" = --transfer-clock ] || [ "$1" = --transfer-16k ] ||
   { [ "$#" -eq 2 ] && [ "$2" != --transfer ] && [ "$2" != --transfer-clock ] &&
     [ "$2" != --transfer-16k ]; }; then
    echo "usage: $0 OUTPUT_DIRECTORY [--transfer|--transfer-clock|--transfer-16k]" >&2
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
tmp=$(mktemp -d "$out/.build.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
variant=$#
profile=${2:-}
set -- -target arm64-apple-macos12.0
if [ "$variant" -eq 2 ]; then
    "$cc" "$@" -c "$src/app.s" -o "$tmp/app.o"
    set -- "$@" -Wa,-defsym,MP_TRANSFER=1
    if [ "$profile" = --transfer-clock ]; then set -- "$@" -Wa,-defsym,MP_CLOCK=1; fi
fi
"$cc" "$@" -c "$src/start.s" -o "$tmp/start.o"
set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign -no_fixup_chains -no_uuid
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
"$ld" "$@" -dylib -install_name /usr/lib/dyld "$tmp/start.o" -o "$tmp/seed"
if [ "$variant" -eq 2 ]; then
    "$ld" "$@" -e _mp_app "$tmp/app.o" -o "$tmp/mp-app"
    # Same instructions at a different LC_MAIN offset: no fixed guest PC.
    "$ld" "$@" -headerpad 0x200 -e _mp_app "$tmp/app.o" -o "$tmp/mp-app-padded"
    chmod 644 "$tmp/mp-app" "$tmp/mp-app-padded"
    if [ "$profile" = --transfer-16k ]; then
        # These additional apps are for the separate MP_COMBINED loader only.
        for align in 1000 4000; do
            "$ld" "$@" -sectalign __TEXT __text "$align" -e _mp_app "$tmp/app.o" \
                -o "$tmp/mp-app-$align"
            chmod 644 "$tmp/mp-app-$align"
        done
    fi
    set -- --apps "$tmp/mp-app" "$tmp/mp-app-padded"
else
    set --
fi
python3 "$src/fixture.py" --wrap "$tmp/seed" "$tmp/mp-dyld" "$@"
if [ "$variant" -eq 2 ]; then
    mv "$tmp/mp-app" "$tmp/mp-app-padded" "$out/"
    if [ "$profile" = --transfer-16k ]; then
        mv "$tmp/mp-app-1000" "$tmp/mp-app-4000" "$out/"
    fi
fi
mv "$tmp/mp-dyld" "$out/"
