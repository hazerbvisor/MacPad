#!/bin/sh
set -eu
dir=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Wpedantic -Werror \
    "$dir/mp_image.c" "$dir/mp_chain_inventory.c" "$dir/test_chain_inventory.c" \
    -o "$tmp/test-inventory"
"$tmp/test-inventory" "$@"
