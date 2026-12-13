#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_surface.c mp_surface_probe.c ../cpu/mp_cpu.c ../guestdata/mp_guestdata.c test_surface.c -o "$out/test"
"$out/test"
