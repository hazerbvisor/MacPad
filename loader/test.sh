#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d "${TMPDIR:-/tmp}/mp-loader.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror \
  mp_macho.c mp_fixture.c test_loader.c -o "$out/test_loader"
"$out/test_loader"
