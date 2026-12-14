#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$root"
sh guestports/build.sh "$tmp"
sh tests/fixtures/dyld-start/build.sh "$tmp" --transfer-16k
sh tests/fixtures/self-rebase-chain/build.sh "$tmp" --combined-cache
sh tests/fixtures/self-rebase-chain/build.sh "$tmp/config" --combined-cache-config
mode=${1:-}
strict='-std=c11 -Wall -Wextra -Werror -pedantic -DMP_BOOTROUTE_CACHE_TEST'
set -- tests/bootcache/main.c bootroute/mp_bootroute.c guestinit/mp_guestinit.c \
    guestprotect/mp_guestprotect.c bootsvc/mp_bootsvc.c clockpage/mp_clockpage.c \
    darwinabi/mp_darwin.c guestargs/mp_entry.c startup/mp_startup.c ipc/mp_ipc.c \
    guestports/mp_guestports.c darwinmsg/mp_darwinmsg.c darwinmsg/mp_darwinmsg_receive.c \
    guestdata/mp_guestdata.c image/mp_image.c image/mp_chain_inventory.c cpu/mp_cpu.c \
    darwinfiles/mp_darwinfiles.c guestfs/mp_guestfs.c cachemeta/mp_cachemeta.c \
    cachelookup/mp_cachelookup.c cachemap/mp_cachemap.c cachemap/test_fixture.c \
    cacherequest/mp_cacherequest.c
run() {
    "$@" "$tmp/mp-app" "$tmp/mp-app-padded" "$tmp/mp-ports" "$tmp/mp-chain" "$tmp/mp-chain-spaced" \
        "$tmp/config/mp-chain" "$tmp/config/mp-chain-spaced"
}
"${CC:-cc}" $strict ${CFLAGS:--O2} "$@" -o "$tmp/check"
run "$tmp/check"
case "$mode" in
    '') exit 0 ;;
    --qemu)
        strict="$strict -DMP_REPLAY_BOOTCACHE"
        run "$tmp/check" --capture > "$tmp/all.hex"
        # Four linked variants repeat arithmetic in page clearing loops.
        LC_ALL=C sort -u "$tmp/all.hex" > "$tmp/blocks.hex"
        "${CC:-cc}" $strict ${CFLAGS:--O2} cpu/mp_cpu.c jitreplay/generate.c -o "$tmp/gen"
        "$tmp/gen" "$tmp/blocks.hex" "$tmp/leaves.S" "$tmp/table.c"
        "${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static -Ijitreplay \
            -DMP_BOOTCACHE_REPLAY "$@" jitreplay/mp_replay.c "$tmp/table.c" "$tmp/leaves.S" -o "$tmp/arm"
        run "${QEMU:-qemu-aarch64}" "$tmp/arm"
        ;;
    *) echo "usage: sh tests/bootcache/test.sh [--qemu]" >&2; exit 2 ;;
esac
