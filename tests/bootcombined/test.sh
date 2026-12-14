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
sh guestports/build.sh "$tmp" --peers
sh guestports/build.sh "$tmp" --bootstrap
sh tests/fixtures/dyld-start/build.sh "$tmp" --transfer-16k
sh tests/fixtures/self-rebase-chain/build.sh "$tmp" --combined
sh tests/fixtures/self-rebase-chain/build.sh "$tmp/files" --combined-files
case "${1:-}" in
    '') capture='' ;;
    --qemu) capture=-DMP_PEERS_CAPTURE ;;
    *) echo "usage: sh tests/bootcombined/test.sh [--qemu]" >&2; exit 2 ;;
esac
strict='-std=c11 -Wall -Wextra -Werror -pedantic'
set -- \
    tests/bootcombined/files.c darwinfiles/mp_darwinfiles.c guestfs/mp_guestfs.c cachemeta/mp_cachemeta.c \
    tests/bootcombined/main.c bootroute/mp_bootroute.c guestinit/mp_guestinit.c \
    guestprotect/mp_guestprotect.c bootsvc/mp_bootsvc.c clockpage/mp_clockpage.c \
    darwinabi/mp_darwin.c guestargs/mp_entry.c startup/mp_startup.c ipc/mp_ipc.c \
    tests/bootcombined/ports.c tests/bootcombined/lifecycle.c tests/bootcombined/bootstrap.c tests/bootcombined/peers.c guestports/mp_guestports.c \
    darwinmsg/mp_darwinmsg.c darwinmsg/mp_darwinmsg_receive.c guestdata/mp_guestdata.c \
    image/mp_image.c image/mp_chain_inventory.c cpu/mp_cpu.c
run() {
    "$@" "$tmp/mp-app" "$tmp/mp-app-padded" "$tmp/mp-chain" "$tmp/mp-chain-spaced" \
        "$tmp/mp-app-1000" "$tmp/mp-app-4000" "$tmp/files/mp-chain" "$tmp/files/mp-chain-spaced" \
        "$tmp/mp-ports" "$tmp/mp-ports-events" "$tmp/mp-ports-reset" "$tmp/mp-ports-peers" "$tmp/mp-ports-bootstrap"
}
"${CC:-cc}" $strict ${CFLAGS:--O2} $capture "$@" -o "$tmp/check"
if [ -z "$capture" ]; then
    run "$tmp/check"
    exit 0
fi
run "$tmp/check" > "$tmp/trace"
sed -n 's/^peer: //p' "$tmp/trace" | LC_ALL=C sort -u > "$tmp/keys"
# Reuse the existing bounded linked-boot profile for the additional bootstrap slices.
"${CC:-cc}" $strict ${CFLAGS:--O2} -DMP_REPLAY_BOOTCACHE cpu/mp_cpu.c jitreplay/generate.c -o "$tmp/gen"
"$tmp/gen" "$tmp/keys" "$tmp/leaves.S" "$tmp/table.c"
"${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static -Ijitreplay -DMP_PEERS_REPLAY -DMP_REPLAY_BOOTCACHE \
    "$@" jitreplay/mp_replay.c "$tmp/table.c" "$tmp/leaves.S" -o "$tmp/arm"
run "${QEMU:-qemu-aarch64}" "$tmp/arm"
