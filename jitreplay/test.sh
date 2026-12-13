#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
strict='-std=c11 -Wall -Wextra -Werror -pedantic'
"${CC:-cc}" $strict ${CFLAGS:--O2} ../cpu/mp_cpu.c generate.c -o "$out/gen"

# No partial output, even on an invalid record following a valid one.
reject() {
    if "$out/gen" "$out/bad" "$out/bad.S" "$out/bad.c" 2>"$out/log"; then
        echo "jitreplay unexpectedly accepted $1" >&2
        exit 1
    fi
    grep -q 'malformed, unsupported or over-limit' "$out/log"
    test ! -e "$out/bad.S" && test ! -e "$out/bad.c"
}
: > "$out/bad"; reject empty
printf '\n' > "$out/bad"; reject blank
printf '20088052' > "$out/bad"; reject missing-LF
printf '20088052\n2008\n' > "$out/bad"; reject partial-word
printf '20088052a\n' > "$out/bad"; reject partial-byte
printf '1F2003D5\n' > "$out/bad"; reject uppercase
printf '1f2003dg\n' > "$out/bad"; reject nonhex
printf '20088052\r\n' > "$out/bad"; reject CR
printf '20088052\00020088052\n' > "$out/bad"; reject NUL
printf ' 20088052\n' > "$out/bad"; reject whitespace
printf '20088052\n20088052c0035fd6\n' > "$out/bad"; reject return
printf '011000d4\n' > "$out/bad"; reject trap
printf '000040f9\n' > "$out/bad"; reject load
awk 'BEGIN { for(i=0;i<65;i++) printf "1f2003d5"; print "" }' > "$out/bad"; reject overlong
awk 'BEGIN { for(i=0;i<1025;i++) print "20088052" }' > "$out/bad"; reject too-many-lines
# 129 different MOVZ instructions (first two bytes little endian).
awk 'BEGIN { for(i=0;i<129;i++) printf "%02x%02x8052\n",(32*i)%256,int(i/8) }' > "$out/bad"
reject too-many-keys

# Every boundary inclusive: 128 distinct keys, 1024 rows, longest key 64 words.
awk 'BEGIN {
    for(i=0;i<127;i++) printf "%02x%02x8052\n",(32*i)%256,int(i/8)
    for(i=0;i<64;i++) printf "0000018b"
    print ""
    for(i=128;i<1024;i++) print "00008052"
}' > "$out/full"
"$out/gen" "$out/full" "$out/full.S" "$out/full.c"
test "$(grep -c '^extern void' "$out/full.c")" = 128

printf '00040091ff4300d1\n20088052\n' > "$out/keys"
cat "$out/keys" "$out/keys" > "$out/duplicates"
"$out/gen" "$out/keys" "$out/first.S" "$out/first.c"
"$out/gen" "$out/duplicates" "$out/leaves.S" "$out/table.c"
cmp "$out/first.S" "$out/leaves.S"
cmp "$out/first.c" "$out/table.c"
if "$out/gen" "$out/keys" "$out/new.S" "$out/keys" 2>"$out/log"; then
    echo "jitreplay clobbered an existing file" >&2; exit 1
fi
test ! -e "$out/new.S"
printf '00040091ff4300d1\n20088052\n' | cmp - "$out/keys"
echo "jitreplay: strict parsing, bounds, duplicate removal and deterministic generation passed"

# --qemu additionally tests real translated leaves off-device.
mode=${1:-}
set -- -I. ../cpu/mp_cpu.c mp_replay.c test_replay.c "$out/table.c"
"${CC:-cc}" $strict ${CFLAGS:--O2} -DMP_REPLAY_TEST_DOUBLES "$@" -o "$out/host"
"$out/host"
if [ "$mode" = --qemu ]; then
    "${AARCH64_CC:-aarch64-linux-gnu-gcc}" $strict -O2 -static "$@" "$out/leaves.S" -o "$out/arm"
    "${QEMU:-qemu-aarch64}" "$out/arm"
elif [ "$(uname -m)" = arm64 ] || [ "$(uname -m)" = aarch64 ]; then
    "${CC:-cc}" $strict ${CFLAGS:--O2} "$@" "$out/leaves.S" -o "$out/arm"
    "$out/arm"
else
    echo "jitreplay: ARM64 execution skipped (use --qemu or an ARM64 host)"
fi
