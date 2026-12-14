#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
set -- ../bootplan/mp_bootplan.c ../bootloader/mp_bootloader.c ../cpu/mp_cpu.c ../guestargs/mp_entry.c mp_entryproof.c
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    "$@" test_entryproof.c -o "$tmp/entryproof"
"$tmp/entryproof"
# No guest path or credentials: only the trusted local metadata helper.
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
    ../bootloader/mp_bootloader.c ../bootloader/mp_bootloader_fd.c \
    ../tools/identity7/profile.c -o "$tmp/profile"
python3 -I -B fixture7.py "$tmp/profile" > "$tmp/original7.h"
# shellcheck disable=SC2086
"${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic -I"$tmp" \
    "$@" ../startup/mp_startup.c test_entryproof7.c -o "$tmp/entryproof7"
"$tmp/entryproof7"
