#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/macpad-trace.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
binary="$tmp/test"
"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Werror ${CFLAGS:--O2} mp_trace.c test_trace.c -o "$binary"
"$binary"
