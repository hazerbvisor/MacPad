#!/bin/sh
# No Apple binaries. Pass the output of build-loader.sh --self-rebase7.
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ]; then
    echo "usage: $0 PATH_TO_SELF_REBASE7" >&2
    exit 2
fi
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -I -B "$here/pin.py" "$1" >"$tmp/fixture.h"
cd "$here/../.."
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    -I"$tmp" -I. tests/selfrebase7/main.c cpu/mp_cpu.c bootloader/mp_bootloader.c \
    guestauth/mp_guest_auth.c image/mp_image.c -o "$tmp/verify"
"$tmp/verify"
