#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cpu=${CPU_DIR:-../cpu}
cache=${JITCACHE_DIR:-../jitcache}
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    -I"$cpu" -I"$cache" "$cpu/mp_cpu.c" "$cache/mp_jitcache.c" generate.c -o "$out/generate"
"$out/generate" > "$out/check.S"
echo "jitverify: 68 fixed answers, 288 LSL checks, emitter/cache agreement and 96 excluded-op checks passed"
if [ "${1:-}" = --qemu ]; then
    "${CLANG:-clang}" --target=aarch64-linux-gnu -nostdlib -static -fuse-ld=lld \
        "$out/check.S" -o "$out/check"
    "${QEMU:-qemu-aarch64}" "$out/check" || { echo "linked ARM64 check failed: $?" >&2; exit 1; }
elif [ "$(uname -s):$(uname -m)" = Darwin:arm64 ]; then
    "${CC:-cc}" -arch arm64 "$out/check.S" -o "$out/check"
    "$out/check" || { echo "linked ARM64 check failed: $?" >&2; exit 1; }
else
    echo "jitverify: ARM64 execution skipped (use --qemu or an arm64 Mac)"
    exit 0
fi
echo "jitverify: 230 linked ARM64 leaves matched guest state and preserved host ABI sentinels (not live JIT)"
