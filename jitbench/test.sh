#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# shellcheck disable=SC2086
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic ${CFLAGS:--O2} \
    -Icpu -Ijitnative -Ijitcache cpu/mp_cpu.c jitcache/mp_jitcache.c jitnative/mp_native.c jitbench/main.c -o "$tmp/bench"
"$tmp/bench" "$@"
