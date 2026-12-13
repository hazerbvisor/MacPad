#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# CFLAGS is a list of compiler flags supplied by the test runner.
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_darwinmsg.c ../guestdata/mp_guestdata.c ../ipc/mp_ipc.c \
    test_darwinmsg.c -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_darwinmsg.c mp_darwinmsg_receive.c ../guestdata/mp_guestdata.c ../ipc/mp_ipc.c \
    test_receive.c -o "$tmp/receive"
"$tmp/receive"
