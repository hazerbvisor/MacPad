#!/bin/sh
# Opt-in only. Runs an original, freestanding AArch64 fixture under TCG.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CLANG:-clang}" --target=aarch64-none-elf -march=armv8.3-a -mgeneral-regs-only \
    -std=c11 -Wall -Wextra -Werror -O2 -ffreestanding -fno-stack-protector \
    -nostdlib -fuse-ld=lld -Wl,-Ttext=0x40080000,-e,_start -Iguestauth \
    tests/pauth-oracle/start.S tests/pauth-oracle/oracle.c guestauth/mp_guest_auth.c \
    -o "$tmp/oracle.elf"
python3 - "$tmp/oracle.elf" <<'PY'
import os
import subprocess
import sys

cmd = [
    os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"),
    "-machine", "virt", "-accel", "tcg", "-cpu", "max,pauth-qarma5=on",
    "-nodefaults", "-nic", "none", "-display", "none", "-serial", "stdio", "-monitor", "none",
    "-kernel", sys.argv[1],
]
result = subprocess.run(cmd, timeout=15, stdout=subprocess.PIPE, check=True)
print(result.stdout.decode("ascii"))
if result.stdout != b"PASS: 516 PACIA/AUTIA comparisons and 519 software rejections":
    sys.exit("PAuth oracle failed")
PY
