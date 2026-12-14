#!/bin/sh
# Observe the installed Apple linker on one self-authored input. Do not run it.
set -eu
usage() {
    echo "usage: $0 OUTPUT_DIRECTORY [--profile7|--self-rebase7|--self-seal7|--self-call7]" >&2
    exit 2
}
[ -n "${1:-}" ] || usage
profile=${2:-}
entry=_main
case "$#:$profile" in
    1:) source=main.s ;;
    2:--profile7) source=profile7.s ;;
    2:--self-rebase7|2:--self-seal7) source=self-rebase7.s ;;
    2:--self-call7) source=self-rebase7.s; entry=_bootstrap ;;
    *) usage ;;
esac

if [ -z "${APPLE_LD:-}" ] && ! command -v xcrun >/dev/null 2>&1; then
    echo 'SKIP: no Xcode linker selected'
    exit 0
fi
ld=${APPLE_LD:-$(xcrun --find ld)}
if [ -z "${LLVM_MC:-}" ]; then
    cc=${CLANG:-$(xcrun --find clang)}
fi
src=$(CDPATH='' cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
out=$(CDPATH='' cd "$1" && pwd)
tmp=$(mktemp -d "$out/.build-loader.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
set -- "$src/$source" -o "$tmp/main.o"
if [ -n "${LLVM_MC:-}" ]; then
    assembler=$LLVM_MC
    define=-defsym=
    set -- -triple=arm64e-apple-macos12.0 -filetype=obj "$@"
else
    assembler=$cc
    define=-Wa,-defsym,
    set -- -target arm64e-apple-macos12.0 -c "$@"
fi
case "$profile" in
    --self-seal7|--self-call7) set -- "${define}MP_SELF_SEAL=1" "$@" ;;
esac
if [ "$profile" = --self-call7 ]; then set -- "${define}MP_SELF_CALL=1" "$@"; fi
"$assembler" "$@"

set -- -arch arm64e -platform_version macos 12.0 12.0 \
    -dylinker -dylinker_install_name /usr/lib/dyld -e "$entry" -fixup_chains
if [ -n "$profile" ]; then
    # The literal has no relocations; classic ld marks TPRO_CONST SG_NORELOC.
    printf 'Original\000' > "$tmp/tpro"
    set -- "$@" -Z -data_const -no_compact_unwind -sectcreate __TPRO_CONST __const "$tmp/tpro"
fi
if [ "${MACPAD_LD_CLASSIC:-0}" = 1 ]; then
    set -- -ld_classic "$@"
fi

result=0
"$ld" "$@" "$tmp/main.o" -o "$tmp/mp-arm64e-loader" >"$tmp/ld.log" 2>&1 || result=$?
cat "$tmp/ld.log"
if grep -Eiq '(-dylinker|-ld_classic|-fixup_chains).*(not (yet )?(supported|implemented)|no longer supported)|((unsupported|unknown|unrecognized) option|unknown argument|unknown option:)[^[:alnum:]]*(-dylinker|-ld_classic|-fixup_chains)' "$tmp/ld.log"; then
    echo 'SKIP: selected linker explicitly lacks the requested dylinker mode'
    exit 0
fi
[ "$result" -eq 0 ] || exit "$result"
if [ -n "$profile" ]; then
    python3 -I -B "$src/check-loader.py" "$profile" "$tmp/mp-arm64e-loader"
    "${CC:-cc}" -O2 -std=c11 -Wall -Wextra -Werror -pedantic -I"$src/../../bootloader" \
        "$src/../../bootloader/mp_bootloader.c" "$src/../../bootloader/mp_bootloader_fd.c" \
        "$src/check-profile7.c" -o "$tmp/check-profile7"
    "$tmp/check-profile7" "$tmp/mp-arm64e-loader"
else
    python3 -I -B "$src/check-loader.py" "$tmp/mp-arm64e-loader"
fi
mv "$tmp/mp-arm64e-loader" "$out/mp-arm64e-loader"
