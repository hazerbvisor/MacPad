#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    ../bootplan/mp_bootplan.c ../cpu/mp_cpu.c mp_entryproof.c test_entryproof.c \
    -o "$tmp/entryproof"
"$tmp/entryproof"
