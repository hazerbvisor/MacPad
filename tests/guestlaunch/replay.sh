#!/bin/sh
# Capture arithmetic from the real guest-launch test; never install code at runtime.
set -eu
cd "$(dirname "$0")/../.."
mode=""
case "$#:${1:-}" in
    0:) ;;
    1:--require|1:--qemu) mode=$1 ;;
    *) echo "usage: $0 [--require|--qemu]" >&2; exit 2 ;;
esac
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
flags="-std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2}"
include=-Ijitreplay
sources=
for unit in cpu guestdata guestfs guestcall guestfault ipc scheduler services surfaces; do
    include="$include -I$unit"
    file=$unit
    if [ "$unit" = surfaces ]; then file=surface; fi
    sources="$sources $unit/mp_$file.c"
done
# Redirect just this translation unit. mp_cpu.c retains its real entry points.
fixture() {
    "$1" $flags $include -Dmain=mp_guestlaunch_main -Dmp_cpu_run_mapped=mp_launch_run \
        -c tests/guestlaunch/main.c -o "$tmp/fixture.o"
}
fixture "$cc"
"$cc" $flags $include "$tmp/fixture.o" tests/guestlaunch/replay.c $sources -o "$tmp/capture"
"$tmp/capture" "$tmp/blocks.hex" > "$tmp/reference"
cat "$tmp/reference"
"$cc" $flags -Icpu cpu/mp_cpu.c jitreplay/generate.c -o "$tmp/gen"
"$tmp/gen" "$tmp/blocks.hex" "$tmp/blocks.S" "$tmp/blocks.c"
if [ "$mode" = --qemu ]; then
    cc=${AARCH64_CC:-aarch64-linux-gnu-gcc}
    fixture "$cc"
    flags="$flags -static"
elif [ "$(uname -m)" != arm64 ] && [ "$(uname -m)" != aarch64 ]; then
    echo "guest launch: offline ARM64 execution unavailable; capture only"
    if [ "$mode" = --require ]; then exit 1; fi
    exit 0
fi

replay() {
    "$cc" $flags $include -DMP_LAUNCH_REPLAY "$tmp/fixture.o" tests/guestlaunch/replay.c \
        $sources jitreplay/mp_replay.c "$tmp/$1.S" "$tmp/$1.c" -o "$tmp/replay"
    if [ "$mode" = --qemu ]; then "${QEMU:-qemu-aarch64}" "$tmp/replay"
    else "$tmp/replay"; fi
}
replay blocks > "$tmp/observed"
cmp "$tmp/reference" "$tmp/observed"
# A missing block must fail even when interpreter fallback gives the right pixel.
awk 'NR==1 { key=$0 } $0!=key' "$tmp/blocks.hex" > "$tmp/partial.hex"
"$tmp/gen" "$tmp/partial.hex" "$tmp/partial.S" "$tmp/partial.c"
if replay partial > "$tmp/negative" 2>&1; then
    echo "guest launch accepted a missing translation" >&2; exit 1
fi
grep -q 'guest launch replay incomplete' "$tmp/negative"
echo "PASS: offline ARM64 guest launch matched interpreter; missing translation rejected (not live JIT)"
