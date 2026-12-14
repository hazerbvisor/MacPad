#!/bin/sh
# Explicit offline inventory. Preserve the caller's working directory for paths.
set -eu
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
bl="$here/../../bootloader"
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    "$bl/mp_bootloader.c" "$bl/mp_bootloader_fd.c" "$here/profile.c" -o "$tmp/profile"
if [ "$#" -eq 1 ] && [ "$1" = --test ]; then
    python3 -I -B "$here/test.py" "$tmp/profile"
else
    python3 -I -B "$here/check.py" "$tmp/profile" "$@"
fi
