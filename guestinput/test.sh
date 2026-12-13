#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
strict='-std=c11 -Wall -Wextra -Werror -pedantic'
"${CC:-cc}" $strict ${CFLAGS:--O2} ../cpu/mp_cpu.c ../jitreplay/generate.c -o "$out/gen"
printf '4500030b\n' > "$out/key" # add w5,w2,w3
"$out/gen" "$out/key" "$out/leaf.S" "$out/table.c"
mode=${1:-}
set -- -I../jitreplay mp_input.c test_input.c ../cpu/mp_cpu.c ../guestdata/mp_guestdata.c \
    ../jitreplay/mp_replay.c "$out/table.c"
"${CC:-cc}" $strict ${CFLAGS:--O2} -DMP_INPUT_REPLAY_DOUBLE "$@" -o "$out/host"
"$out/host"
if [ "$mode" = --qemu ]; then
    "${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static "$@" "$out/leaf.S" -o "$out/arm"
    "${QEMU:-qemu-aarch64}" "$out/arm"
elif [ "$(uname -m)" = arm64 ] || [ "$(uname -m)" = aarch64 ]; then
    "${CC:-cc}" $strict ${CFLAGS:--O2} "$@" "$out/leaf.S" -o "$out/arm"
    "$out/arm"
fi
