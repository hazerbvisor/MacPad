#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$root"
sh guestports/build.sh "$tmp"
sh guestports/build.sh "$tmp" --events
sh guestports/build.sh "$tmp" --reset
sh tests/fixtures/dyld-start/build.sh "$tmp" --transfer-16k
sh tests/fixtures/self-rebase-chain/build.sh "$tmp" --combined
sh tests/fixtures/self-rebase-chain/build.sh "$tmp/files" --combined-files
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    tests/bootcombined/files.c darwinfiles/mp_darwinfiles.c guestfs/mp_guestfs.c cachemeta/mp_cachemeta.c \
    tests/bootcombined/main.c bootroute/mp_bootroute.c guestinit/mp_guestinit.c \
    guestprotect/mp_guestprotect.c bootsvc/mp_bootsvc.c clockpage/mp_clockpage.c \
    darwinabi/mp_darwin.c guestargs/mp_entry.c startup/mp_startup.c ipc/mp_ipc.c \
    tests/bootcombined/ports.c tests/bootcombined/lifecycle.c guestports/mp_guestports.c \
    darwinmsg/mp_darwinmsg.c darwinmsg/mp_darwinmsg_receive.c guestdata/mp_guestdata.c \
    image/mp_image.c image/mp_chain_inventory.c cpu/mp_cpu.c -o "$tmp/check"
"$tmp/check" "$tmp/mp-app" "$tmp/mp-app-padded" "$tmp/mp-chain" "$tmp/mp-chain-spaced" \
    "$tmp/mp-app-1000" "$tmp/mp-app-4000" "$tmp/files/mp-chain" "$tmp/files/mp-chain-spaced" "$tmp/mp-ports" "$tmp/mp-ports-events" "$tmp/mp-ports-reset"
