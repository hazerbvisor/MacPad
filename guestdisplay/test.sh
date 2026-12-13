#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_display.c ../surfaces/mp_surface.c ../cpu/mp_cpu.c ../guestdata/mp_guestdata.c \
    ../guestinput/mp_input.c test_display.c -o "$out/test"
"$out/test"
