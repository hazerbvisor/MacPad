#!/bin/sh
set -eu
cd "$(dirname "$0")"
binary=$(mktemp "${TMPDIR:-/tmp}/macpad-trace.XXXXXXXX")
trap 'rm -f "$binary"' EXIT
"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Werror ${CFLAGS:--O2} mp_trace.c test_trace.c -o "$binary"
"$binary"
