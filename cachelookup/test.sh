#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    ../cachemeta/mp_cachemeta.c mp_cachelookup.c test_cachelookup.c -o "$tmp/check"
"$tmp/check"
