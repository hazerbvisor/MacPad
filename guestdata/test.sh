#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d "${TMPDIR:-/tmp}/macpad-guestdata.XXXXXXXX")
trap 'rm -f "$out/test"; rmdir "$out"' EXIT
# CFLAGS is a list of compiler flags supplied by the test runner.
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_guestdata.c test_guestdata.c -o "$out/test"
"$out/test"
