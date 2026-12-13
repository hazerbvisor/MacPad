#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    -I../cpu -I../jitcache mp_native.c ../cpu/mp_cpu.c ../jitcache/mp_jitcache.c test_native.c -o "$tmp/test"
"$tmp/test" "$@"
