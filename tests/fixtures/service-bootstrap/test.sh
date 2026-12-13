#!/bin/sh
set -eu
cd "$(dirname "$0")/../../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    -Idarwinmsg -Iservices tests/fixtures/service-bootstrap/main.c \
    darwinmsg/mp_darwinmsg.c darwinmsg/mp_darwinmsg_receive.c \
    guestdata/mp_guestdata.c ipc/mp_ipc.c scheduler/mp_scheduler.c \
    services/mp_services.c -o "$tmp/test"
"$tmp/test"
