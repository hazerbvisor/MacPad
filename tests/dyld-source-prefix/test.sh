#!/bin/sh
# Opt-in/local only. Never passes shipping files through a loader gate.
set -eu
if [ "$#" -lt 1 ] || [ "$#" -gt 4 ] || [ ! -d "$1" ]; then
    echo "usage: sh tests/dyld-source-prefix/test.sh PINNED_DYLD_SOURCE_DIRECTORY [PINNED_XNU_SOURCE_DIRECTORY [--rebase-stop | --rebase-stack LLVM_SOURCE_DIRECTORY | --rebase-chained LLVM_SOURCE_DIRECTORY]]" >&2
    exit 2
fi
source=$(CDPATH='' cd "$1" && pwd)
shift
profile=
llvm=
chain_link=-no_fixup_chains
if [ "$#" -eq 3 ]; then
    case "$2" in
        --rebase-stack) chain_profile='' ;;
        --rebase-chained)
            chain_link=-fixup_chains
            chain_profile=-DMP_SOURCE_CHAIN_PROBE
            ;;
        *) exit 2 ;;
    esac
    llvm=$(CDPATH='' cd "$3" && pwd)
    profile="-DMP_SOURCE_REBASE_STOP -DMP_SOURCE_BLOCKS_STACK $chain_profile"
    set -- "$1"
elif [ "$#" -eq 2 ]; then
    if [ "$2" != --rebase-stop ]; then exit 2; fi
    profile=-DMP_SOURCE_REBASE_STOP
    set -- "$1"
fi
if [ "$#" -eq 1 ]; then
    set -- "$(CDPATH='' cd "$1" && pwd)"
    profile="-DMP_SOURCE_CACHE_PROBE $profile"
fi
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd "$here/../.." && pwd)
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cd "$root"

python3 -I -B "$here/generate.py" "$source" "$out" "$@"
clang=${CLANG:-clang}
ld=${LD64:-ld64.lld}
target=arm64-apple-macos12.0
start="$out/start.cpp"
blocks=
extras=
case "$profile" in
    *-DMP_SOURCE_REBASE_STOP*)
        python3 -I -B "$here/rebase_reference.py" "$out" "$source" "$1"
        start="$out/rebase.cpp"
        blocks=-fblocks
        bridge=
        if [ -n "$llvm" ]; then
            python3 -I -B "$here/blocks_reference.py" "$llvm" "$out"
            "$clang" -target "$target" -std=c11 -ffreestanding -mgeneral-regs-only \
                -fno-vectorize -fno-slp-vectorize -fno-stack-protector -fno-unwind-tables \
                -fvisibility=hidden -O2 -Wall -Wextra -Werror -c "$out/blocks.c" -o "$out/blocks.o"
            bridge=-Wa,-defsym,MP_SOURCE_BLOCKS_STACK=1
        fi
        "$clang" -target "$target" $bridge -c "$here/rebase_bridge.s" -o "$out/rebase_bridge.o"
        extras=rebase_bridge.o
        ;;
esac
"$clang" -target "$target" -I"$out" -c "$out/dyldStartup.s" -o "$out/entry.o"
"$clang" -target "$target" -c "$here/bridge.s" -o "$out/bridge.o"
"$clang" -target "$target" -x c++ -std=c++17 -ffreestanding -mgeneral-regs-only $blocks \
    -fno-vectorize -fno-slp-vectorize -fno-stack-protector -fno-exceptions -fno-rtti \
    -fno-unwind-tables -fno-asynchronous-unwind-tables -fvisibility=hidden -O2 \
    -Wall -Wextra -Werror -Wno-unused-private-field -c "$start" -o "$out/start.o"

set -- -arch arm64 -platform_version macos 12.0 12.0 -no_adhoc_codesign "$chain_link" -no_uuid
case "${ld##*/}" in
    lld|lld-[0-9]*) set -- -flavor darwin "$@" ;;
esac
set -- "$@" -e __dyld_start "$out/entry.o" "$out/start.o" "$out/bridge.o"
if [ -n "$extras" ]; then
    set -- "$@" "$out/$extras"
fi
if [ -n "$llvm" ]; then
    set -- "$@" "$out/blocks.o"
fi
"$ld" "$@" -o "$out/proof"
chmod 600 "$out/proof"
python3 -I -B - "$out/proof" "$out/source_image.h" <<'PY'
from pathlib import Path
import sys
data = Path(sys.argv[1]).read_bytes()
if not 0 < len(data) <= 1_048_576:
    raise SystemExit("invalid source reference size")
rows = (",".join(map(str, data[i:i + 32])) for i in range(0, len(data), 32))
Path(sys.argv[2]).write_text("static const uint8_t source_image[] = {\n" + ",\n".join(rows) + "\n};\n")
PY

"${CC:-cc}" -I"$out" -std=c11 -Wall -Wextra -Werror -pedantic $profile ${CFLAGS:--O2} \
    "$here/check.c" startup/mp_startup.c guestargs/mp_entry.c image/mp_image.c \
    cpu/mp_cpu.c darwinabi/mp_darwin.c clockpage/mp_clockpage.c bootsvc/mp_bootsvc.c \
    -o "$out/check"
if [ -n "${RUNNER:-}" ]; then
    "$RUNNER" "$out/check"
else
    "$out/check"
fi
