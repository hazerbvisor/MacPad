#!/bin/sh
set -eu
dir=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Wpedantic -Werror \
    "$dir/mp_darwin.c" "$dir/test_darwin.c" "$dir/../cpu/mp_cpu.c" \
    "$dir/../image/mp_image.c" -o "$tmp/test-abi"
if [ "$#" -eq 0 ]; then
    "$tmp/test-abi"
elif [ "$#" -eq 1 ] && [ "$1" = --linked ]; then
    "${CLANG:-clang}" -target arm64-apple-macos11 -c "$dir/probe.s" -o "$tmp/probe.o"
    ld=${LD64:-ld64.lld}
    if [ -z "${LD64:-}" ] && ! command -v "$ld" >/dev/null 2>&1; then ld=lld; fi
    set -- -arch arm64 -platform_version macos 11.0 11.0 -no_fixup_chains -e _main
    case "${ld##*/}" in
        lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
    esac
    "$ld" "$@" "$tmp/probe.o" -o "$tmp/mp-abi"
    "$tmp/test-abi" "$tmp/mp-abi"
else
    echo 'usage: sh darwinabi/test.sh [--linked]' >&2
    exit 2
fi
