#!/bin/sh
set -eu
dir=$(CDPATH='' cd "$(dirname "$0")" && pwd)
if [ "$#" -ne 0 ] && [ "$#" -ne 3 ]; then
    echo 'usage: sh tools/test.sh [APP DYLIB DYLINKER]' >&2
    exit 2
fi
python3 -I -B "$dir/test_preflight.py" "$@"
python3 -I -B "$dir/test_cache_inventory.py"
