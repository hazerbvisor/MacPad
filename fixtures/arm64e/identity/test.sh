#!/bin/sh
# Optional test for one specific, self-authored, classic-linker fixture.
set -eu
if [ "$#" -ne 1 ] || [ -z "$1" ]; then
    echo "usage: $0 PATH_TO_ORIGINAL_FIXTURE" >&2
    exit 2
fi
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -I -B "$here/pin.py" "$1" >"$tmp/fixture_word.h"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    -I"$tmp" "$here/retire.c" "$here/../../../cpu/mp_cpu.c" -o "$tmp/retire"
"$tmp/retire"
