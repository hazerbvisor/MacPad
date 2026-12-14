#!/bin/sh
set -eu
cd "$(dirname "$0")"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wpedantic ${CFLAGS:--O2} mp_cpu.c test_cpu.c -o "$build/test-cpu"
"$build/test-cpu"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wpedantic ${CFLAGS:--O2} mp_cpu.c test_mapped.c -o "$build/test-mapped"
"$build/test-mapped"

if [ "${1:-}" = "--compiled" ]; then
    for source in copy_vector resolve_slot align_frame find_metadata rebase_plain clock_flag clock_retry chain_index thread_data; do
        "${CLANG:-clang}" --target=arm64-apple-macos11 -Os -ffreestanding -fno-stack-protector \
            -fno-unroll-loops -fno-vectorize -fno-slp-vectorize -c "$source.c" -o "$build/$source.o"
        "${LLVM_OBJCOPY:-llvm-objcopy}" --dump-section "__TEXT,__text=$build/$source.bin" \
            "$build/$source.o" "$build/copy.o"
    done
    "$build/test-mapped" "$build/copy_vector.bin" "$build/resolve_slot.bin" \
        "$build/align_frame.bin" "$build/find_metadata.bin" "$build/rebase_plain.bin" "$build/clock_flag.bin" "$build/chain_index.bin" "$build/thread_data.bin"
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -Wpedantic ${CFLAGS:--O2} \
        mp_cpu.c ../darwinabi/mp_darwin.c ../clockpage/mp_clockpage.c test_clock_retry.c \
        -o "$build/test-clock-retry"
    "$build/test-clock-retry" "$build/clock_retry.bin"
fi

if [ "${1:-}" = "--arm64" ]; then
    "$build/test-cpu" --assembly >"$build/block.S"
    "${CLANG:-clang}" --target=aarch64-linux-gnu -nostdlib -static -fuse-ld=lld \
        "$build/block.S" -o "$build/block"
    "${QEMU:-qemu-aarch64}" "$build/block"
    echo "CPU: statically linked ARM64 output agrees with interpreted register bank"
fi
