#!/bin/sh
set -eu
files=0
if [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --protect ]; then
    variant=protect
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --mach-init ]; then
    variant=init
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --combined ]; then
    variant=combined
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --combined-files ]; then
    variant=combined
    files=1
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --combined-cache ]; then
    variant=combined
    files=2
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --combined-cache-config ]; then
    variant=combined
    files=3
elif [ "$#" -eq 2 ] && [ -n "$1" ] && [ "$2" = --combined-cache-restart ]; then
    variant=combined
    files=4
elif [ "$#" -eq 1 ] && [ -n "$1" ]; then
    variant=normal
else
    echo "usage: $0 OUTPUT_DIRECTORY [--protect|--mach-init|--combined|--combined-files|--combined-cache|--combined-cache-config|--combined-cache-restart]" >&2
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
if [ "$variant" != normal ]; then set -- "$@" -Wa,-defsym,MP_PROTECT=1; fi
if [ "$variant" = init ] || [ "$variant" = combined ]; then
    set -- "$@" -Wa,-defsym,MP_INIT=1
fi
if [ "$variant" = combined ]; then
    set -- "$@" -Wa,-defsym,MP_COMBINED=1
    (
        set -- -target arm64-apple-macos12.0 -c "$src/../dyld-start/start.s" \
            -Wa,-defsym,MP_TRANSFER=1 -Wa,-defsym,MP_CLOCK=1 -Wa,-defsym,MP_COMBINED=1
        if [ "$files" = 4 ]; then set -- "$@" -Wa,-defsym,MP_CACHE_RESTART=1; fi
        "$cc" "$@" -o "$tmp/entry.o"
    )
fi
if [ "$files" = 1 ]; then
    set -- "$@" -Wa,-defsym,MP_FILES=1
    "$cc" -target arm64-apple-macos12.0 -c "$src/../../../darwinfiles/probe.s" \
        -Wa,-defsym,MP_FILES=1 -o "$tmp/files.o"
elif [ "$files" -ge 2 ]; then
    if [ "$files" != 4 ]; then set -- "$@" -Wa,-defsym,MP_FILES=1; fi
    (
        set -- -target arm64-apple-macos12.0 -c "$src/../../../cacherequest/probe.s" \
            -Wa,-defsym,MP_CACHE_LINK=1
        if [ "$files" -ge 3 ]; then set -- "$@" -Wa,-defsym,MP_CACHE_CONFIG=1; fi
        if [ "$files" = 4 ]; then set -- "$@" -Wa,-defsym,MP_CACHE_RESTART=1; fi
        "$cc" "$@" -o "$tmp/files.o"
    )
fi
"$cc" "$@" -o "$tmp/compact.o"
"$cc" "$@" -Wa,-defsym,MP_SPACED=1 -o "$tmp/spaced.o"
set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign -fixup_chains
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
set -- "$@" -dylib -install_name /usr/lib/dyld
if [ "$variant" = combined ]; then set -- "$@" "$tmp/entry.o"; fi
if [ "$files" != 0 ]; then set -- "$@" "$tmp/files.o"; fi
"$ld" "$@" "$tmp/compact.o" -o "$tmp/compact"
"$ld" "$@" -headerpad 0x5000 "$tmp/spaced.o" -o "$tmp/spaced"
python3 -I -B "$src/fixture.py" "$tmp"
chmod 644 "$tmp/mp-chain" "$tmp/mp-chain-spaced"
mv "$tmp/mp-chain" "$tmp/mp-chain-spaced" "$out/"
