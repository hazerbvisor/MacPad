#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_darwinfiles.c test_darwinfiles.c ../cpu/mp_cpu.c ../guestfs/mp_guestfs.c \
    ../darwinabi/mp_darwin.c ../bootsvc/mp_bootsvc.c ../cachemeta/mp_cachemeta.c -o "$tmp/test"
"$tmp/test"
if [ "$#" = 0 ]; then exit 0; fi
if [ "$#" != 1 ] || [ "$1" != "--assemble" ]; then exit 2; fi
"${CLANG:-clang}" -target aarch64-none-elf -c probe.s -o "$tmp/probe.o"
"${OBJCOPY:-llvm-objcopy}" -O binary --only-section=.text "$tmp/probe.o" "$tmp/actual"
"$tmp/test" --emit > "$tmp/expected"
cmp "$tmp/expected" "$tmp/actual"
echo 'PASS: guest file probe bytes match Clang assembly'
