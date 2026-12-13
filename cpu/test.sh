#!/bin/sh
set -eu
cd "$(dirname "$0")"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wpedantic -O2 mp_cpu.c test_cpu.c -o "$build/test-cpu"
"$build/test-cpu"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wpedantic -O2 mp_cpu.c test_mapped.c -o "$build/test-mapped"
"$build/test-mapped"

if [ "${1:-}" = "--arm64" ]; then
    "$build/test-cpu" --assembly >"$build/block.S"
    "${CLANG:-clang}" --target=aarch64-linux-gnu -nostdlib -static -fuse-ld=lld \
        "$build/block.S" -o "$build/block"
    "${QEMU:-qemu-aarch64}" "$build/block"
    echo "CPU: statically linked ARM64 output agrees with interpreted register bank"
fi
