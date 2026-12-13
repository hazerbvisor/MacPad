#!/bin/sh
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d "${TMPDIR:-/tmp}/mpipc.XXXXXXXX")
trap 'rm -f "$work/test"; rmdir "$work"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -Wconversion -Wshadow \
    "$@" mp_ipc.c tests/test_ipc.c -I. -o "$work/test"
"$work/test"
