#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -pedantic -Wall -Wextra -Werror \
    -DMP_GUEST_AUTH_TEST mp_guest_auth.c test_auth.c -o "$tmp/test"
"$tmp/test"
