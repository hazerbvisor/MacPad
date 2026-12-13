#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
    "${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
        mp_bootloader.c mp_bootloader_fd.c "$1.c" -o "$tmp/$1"
}
build inspect
build test_profile
build test_arm64e
python3 -I -B test_profile.py "$tmp/inspect" "$tmp/test_profile" "$tmp"
