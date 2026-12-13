#!/bin/sh
set -eu
src=$(dirname "$0")
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
compile() {
    "${CC:-cc}" ${CFLAGS:--O2} -std=c11 -Wall -Wextra -Werror -pedantic \
        "$src/mp_link.c" "$@" -o "$build/test-link"
}
compile "$src/test_link.c"
"$build/test-link"
compile "$src/test_chained.c"
"$build/test-link"
if [ "$#" -ne 0 ]; then
    compile "$src/test_chained_files.c" "$src/../image/mp_image.c"
    "$build/test-link" "$@"
fi
