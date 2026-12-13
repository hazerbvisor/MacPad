#!/bin/sh
set -eu
dir=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# CFLAGS supports the same sanitizer flags as the top-level smoke test.
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Wpedantic -Werror \
    "$dir/mp_image.c" "$dir/test_image.c" "$dir/../cpu/mp_cpu.c" \
    "$dir/../jitcache/mp_jitcache.c" -o "$tmp/test-image"
"$tmp/test-image" "$@"
