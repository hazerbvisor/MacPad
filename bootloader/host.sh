#!/bin/sh
# Explicit hosted macOS runner inventory. No searching, copying or execution.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
    mp_bootloader.c mp_bootloader_fd.c inspect.c -o "$tmp/inspect-loader"
if [ "$(uname -s)" != Darwin ] || [ "$(uname -m)" != arm64 ] ||
   [ ! -f /usr/lib/dyld ] || [ -L /usr/lib/dyld ] || [ ! -r /usr/lib/dyld ]; then
    echo 'SKIP: no readable regular standalone dyld on this ARM64 Mac target'
    exit 0
fi
printf 'Host build: '
sw_vers -buildVersion
"$tmp/inspect-loader" /usr/lib/dyld
