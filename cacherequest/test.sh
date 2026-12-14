#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mode=${1:-}
strict='-std=c11 -Wall -Wextra -Werror -pedantic'
set -- ../cpu/mp_cpu.c ../darwinabi/mp_darwin.c ../bootsvc/mp_bootsvc.c \
    ../guestfs/mp_guestfs.c ../darwinfiles/mp_darwinfiles.c ../cachemeta/mp_cachemeta.c \
    ../cachelookup/mp_cachelookup.c ../cachemap/mp_cachemap.c ../cachemap/test_fixture.c \
    mp_cacherequest.c test_cacherequest.c
"${CC:-cc}" $strict ${CFLAGS:--O2} "$@" -o "$tmp/test"
"$tmp/test"
case "$mode" in
    '') exit 0 ;;
    --assemble)
        "${CLANG:-clang}" -target aarch64-none-elf -c probe.s -o "$tmp/probe.o"
        "${OBJCOPY:-llvm-objcopy}" -O binary --only-section=.text "$tmp/probe.o" "$tmp/actual"
        "$tmp/test" --emit > "$tmp/expected"
        cmp "$tmp/expected" "$tmp/actual"
        echo "cacherequest: ARM64 probe bytes match Clang assembly"
        ;;
    --qemu)
        "$tmp/test" --capture > "$tmp/blocks.hex"
        "${CC:-cc}" $strict ${CFLAGS:--O2} ../cpu/mp_cpu.c ../jitreplay/generate.c -o "$tmp/gen"
        "$tmp/gen" "$tmp/blocks.hex" "$tmp/leaves.S" "$tmp/table.c"
        "${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static -I../jitreplay \
            -DMP_REQUEST_REPLAY "$@" ../jitreplay/mp_replay.c "$tmp/table.c" "$tmp/leaves.S" -o "$tmp/arm"
        "${QEMU:-qemu-aarch64}" "$tmp/arm"
        ;;
    *) echo "usage: sh cacherequest/test.sh [--assemble|--qemu]" >&2; exit 2 ;;
esac
