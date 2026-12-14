#!/bin/sh
set -eu
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [LINKED_SELF_CALL7]" >&2
    exit 2
fi
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if [ "$#" -eq 1 ]; then
    python3 -I -B "$here/../selfrebase7/pin.py" "$1" --self-call7 >"$tmp/fixture.h"
fi
cd "$here/../.."
build() {
    name=$1
    shift
    "${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic -I. -I"$tmp" \
        "tests/guestia/$name.c" tests/guestia/gate.c cpu/mp_cpu.c guestauth/mp_guest_auth.c \
        reloc12/mp_reloc12.c "$@" -o "$tmp/$name"
    "$tmp/$name"
}
build synthetic
if [ "$#" -eq 1 ]; then
    build linked bootloader/mp_bootloader.c darwinabi/mp_darwin.c image/mp_image.c
fi
