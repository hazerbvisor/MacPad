#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic -pthread \
    mp_cachemeta.c test_cachemeta.c -o "$tmp/check"
"$tmp/check"
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    mp_cache_v5.c test_cache_v5.c -o "$tmp/check-v5"
"$tmp/check-v5" --all-starts
