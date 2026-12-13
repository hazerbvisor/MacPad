#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    mp_guestnames.c test_guestnames.c ../services/mp_services.c \
    ../scheduler/mp_scheduler.c ../ipc/mp_ipc.c ../guestdata/mp_guestdata.c \
    ../darwinmsg/mp_darwinmsg.c -o "$tmp/test"
"$tmp/test"
