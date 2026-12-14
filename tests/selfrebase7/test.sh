#!/bin/sh
# No Apple binaries. Pass a fresh output of build-loader.sh in the selected mode.
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || [ -z "$1" ]; then
    echo "usage: $0 FIXTURE [--self-seal7|--self-call7]" >&2
    exit 2
fi
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -I -B "$here/pin.py" "$@" >"$tmp/fixture.h"
cd "$here/../.."
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    -I"$tmp" -I. tests/selfrebase7/main.c cpu/mp_cpu.c bootloader/mp_bootloader.c \
    guestauth/mp_guest_auth.c image/mp_image.c darwinabi/mp_darwin.c -o "$tmp/verify"
"$tmp/verify"
