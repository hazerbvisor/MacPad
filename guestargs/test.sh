#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# CFLAGS is a list of compiler flags supplied by the test runner.
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_guestargs.c ../cpu/mp_cpu.c ../startup/mp_startup.c test_guestargs.c -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_entry.c ../startup/mp_startup.c test_entry.c -o "$tmp/entry"
"$tmp/entry"
if [ "$#" = 0 ]; then exit 0; fi
if [ "$#" != 1 ] || [ "$1" != "--assemble" ]; then exit 2; fi
"${CLANG:-clang}" -target aarch64-none-elf -c probe.s -o "$tmp/probe.o"
"${OBJCOPY:-llvm-objcopy}" -O binary --only-section=.text "$tmp/probe.o" "$tmp/actual"
"$tmp/test" --emit > "$tmp/expected"
cmp "$tmp/expected" "$tmp/actual"
"${CLANG:-clang}" -target aarch64-none-elf -Wa,-defsym,MP_HANDOFF=1 -c probe.s -o "$tmp/handoff.o"
"${OBJCOPY:-llvm-objcopy}" -O binary --only-section=.text "$tmp/handoff.o" "$tmp/actual"
"$tmp/test" --emit-handoff > "$tmp/expected"
cmp "$tmp/expected" "$tmp/actual"
echo 'PASS: both assembled variants match every guest instruction'
