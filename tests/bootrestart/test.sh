#!/bin/sh
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$root"
sh guestports/build.sh "$tmp"
sh guestports/build.sh "$tmp" --events
sh tests/fixtures/dyld-start/build.sh "$tmp" --transfer-16k
for dir in input trusted; do
    sh tests/fixtures/self-rebase-chain/build.sh "$tmp/$dir" --combined-cache-restart
    "${CLANG:-clang}" -target aarch64-none-elf -c -I . tests/bootrestart/entry.s -o "$tmp/$dir/entry.o"
    (
        "${CLANG:-clang}" -target arm64-apple-macos12.0 -c tests/bootrestart/app.s -o "$tmp/$dir/app.o"
        ld=${LD64:-ld64.lld}
        if [ -z "${LD64:-}" ] && ! command -v "$ld" >/dev/null 2>&1; then ld=lld; fi
        set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign \
            -no_fixup_chains -no_uuid -e _mp_view "$tmp/$dir/app.o" -o "$tmp/$dir/app"
        case "${ld##*/}" in lld|lld-[0-9]*) set -- -flavor darwin "$@" ;; esac
        "$ld" "$@"
        chmod 644 "$tmp/$dir/app"
    )
    python3 -I -B tests/bootrestart/bytes.py "$tmp/$dir/entry.o" > "$tmp/$dir.inc"
done
cmp "$tmp/input/mp-chain" "$tmp/trusted/mp-chain"
cmp "$tmp/input/mp-chain-spaced" "$tmp/trusted/mp-chain-spaced"
cmp "$tmp/input/app" "$tmp/trusted/app"
cmp "$tmp/input.inc" "$tmp/trusted.inc"
mode=${1:-}
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    boottrace/mp_bootstop.c boottrace/test_stop.c -o "$tmp/test-stop"
"$tmp/test-stop"
strict='-std=c11 -Wall -Wextra -Werror -pedantic -DMP_BOOTROUTE_CACHE_TEST'
set -- tests/bootrestart/main.c boottrace/mp_bootstop.c bootroute/mp_bootroute.c \
    guestinit/mp_guestinit.c \
    guestprotect/mp_guestprotect.c bootsvc/mp_bootsvc.c clockpage/mp_clockpage.c \
    darwinabi/mp_darwin.c guestargs/mp_entry.c startup/mp_startup.c ipc/mp_ipc.c \
    guestports/mp_guestports.c darwinmsg/mp_darwinmsg.c darwinmsg/mp_darwinmsg_receive.c \
    guestdata/mp_guestdata.c image/mp_image.c image/mp_chain_inventory.c cpu/mp_cpu.c \
    darwinfiles/mp_darwinfiles.c guestfs/mp_guestfs.c cachemeta/mp_cachemeta.c \
    cachelookup/mp_cachelookup.c cachemap/mp_cachemap.c cachemap/test_fixture.c \
    cacherequest/mp_cacherequest.c
run() {
    "$@" "$tmp/mp-app" "$tmp/mp-app-padded" "$tmp/mp-ports" "$tmp/mp-ports-events" \
        "$tmp/input/mp-chain" "$tmp/input/mp-chain-spaced" \
        "$tmp/trusted/mp-chain" "$tmp/trusted/mp-chain-spaced" \
        "$tmp/input/app" "$tmp/trusted/app"
}
"${CC:-cc}" $strict -I"$tmp" ${CFLAGS:--O2} "$@" -o "$tmp/check"
if [ "$mode" = --first-stops ]; then
    run "$tmp/check" --first-stops
    exit
fi
run "$tmp/check" > "$tmp/summary"
cat "$tmp/summary"
case "$mode" in
    '') exit 0 ;;
    --qemu)
        strict="$strict -DMP_REPLAY_BOOTCACHE"
        run "$tmp/check" --capture "$tmp/expected" > "$tmp/all.hex"
        # A launcher that exits successfully but runs nothing is not a pass.
        # Require all two layouts x four apps and the entire control summary.
        test "$(wc -l < "$tmp/expected")" -eq 8
        cat "$tmp/summary" >> "$tmp/expected"
        # Two linked layouts repeat arithmetic in page clearing loops.
        LC_ALL=C sort -u "$tmp/all.hex" > "$tmp/blocks.hex"
        "${CC:-cc}" $strict ${CFLAGS:--O2} cpu/mp_cpu.c jitreplay/generate.c -o "$tmp/gen"
        build_arm() {
            base="$tmp/$1"
            shift
            "$tmp/gen" "$base.hex" "$base.S" "$base.c"
            "${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static -I"$tmp" -Ijitreplay \
                -DMP_BOOTCACHE_REPLAY "$@" jitreplay/mp_replay.c "$base.c" "$base.S" -o "$base"
        }
        build_arm blocks "$@"
        run "${QEMU:-qemu-aarch64}" "$tmp/blocks" > "$tmp/observed"
        cmp "$tmp/expected" "$tmp/observed"
        cat "$tmp/observed"
        # Drop a required key. Normal interpreter fallback still yields 42,
        # so fail specifically on a missing translation, not on any error.
        sed '1d' "$tmp/blocks.hex" > "$tmp/partial.hex"
        build_arm partial "$@"
        if run "${QEMU:-qemu-aarch64}" "$tmp/partial" > "$tmp/negative" 2>&1; then
            echo "bootrestart: incomplete replay unexpectedly passed" >&2
            exit 1
        fi
        grep -Fxq 'bootrestart: missing translated block' "$tmp/negative"
        echo "PASS: synthetic offline ARM64 replay matched; missing block rejected (not live JIT or macOS boot)"
        ;;
    *) echo "usage: sh tests/bootrestart/test.sh [--qemu|--first-stops]" >&2; exit 2 ;;
esac
