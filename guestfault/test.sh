#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# CFLAGS is a list of compiler flags supplied by the test runner.
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_guestfault.c test_guestfault.c -o "$tmp/test"
"$tmp/test"
