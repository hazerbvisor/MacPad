#!/bin/sh
set -eu
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$src/../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if [ "$#" -eq 0 ]; then
    sh "$src/build.sh" "$tmp"
    sh "$root/guestprotect/test.sh"
    sh "$root/guestinit/test.sh"
    set -- "$tmp"
elif [ "$#" -ne 1 ]; then
    echo "usage: $0 [DIRECTORY_CONTAINING_BOTH_FIXTURES]" >&2
    exit 2
fi
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    -I"$root/image" -I"$root/cpu" "$src/check.c" \
    "$root/image/mp_image.c" "$root/image/mp_chain_inventory.c" "$root/cpu/mp_cpu.c" -o "$tmp/check"
"$tmp/check" "$1/mp-chain" "$1/mp-chain-spaced"
