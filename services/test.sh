#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wshadow -Wconversion -pedantic ${CFLAGS:--O2} \
    ../ipc/mp_ipc.c ../scheduler/mp_scheduler.c mp_services.c test_services.c -o "$tmp/services"
"$tmp/services"
