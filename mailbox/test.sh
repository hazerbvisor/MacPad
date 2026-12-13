#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/macpad-mailbox.XXXXXXXX")
trap 'rm -f "$tmp/test"; rmdir "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:-} \
    mp_mailbox.c ../ipc/mp_ipc.c test_mailbox.c -o "$tmp/test"
"$tmp/test"
