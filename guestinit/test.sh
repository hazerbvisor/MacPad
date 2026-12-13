#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$here/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sh "$root/tests/fixtures/self-rebase-chain/build.sh" "$tmp" --mach-init
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    "$here/test_guestinit.c" "$here/mp_guestinit.c" "$root/ipc/mp_ipc.c" \
    "$root/guestprotect/mp_guestprotect.c" "$root/darwinabi/mp_darwin.c" \
    "$root/cpu/mp_cpu.c" "$root/image/mp_image.c" "$root/image/mp_chain_inventory.c" \
    -o "$tmp/check"
"$tmp/check" "$tmp/mp-chain" "$tmp/mp-chain-spaced"
