#!/bin/sh
set -eu
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [path-to-original-mp-arm64e]" >&2
    exit 2
fi
root=$(CDPATH='' cd "$(dirname "$0")/.." && pwd)
if [ "$#" -eq 1 ]; then
    python3 -I -B "$root/fixtures/arm64e/check.py" "$1"
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    "$root/reloc12/mp_reloc12.c" "$root/reloc12/test_reloc12.c" \
    "$root/guestauth/mp_guest_auth.c" "$root/cpu/mp_cpu.c" -o "$tmp/test"
"$tmp/test" "$@"
