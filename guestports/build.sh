#!/bin/sh
# Link an original, import-free test executable as guest data only.
set -eu
source=probe.s
case "$#:${2:-}" in
    1:) suffix=''; define='' ;;
    2:--events) suffix=-events; define=-DMP_GUESTPORTS_EVENTS ;;
    2:--reset) suffix=-reset; define=-DMP_GUESTPORTS_RESET ;;
    2:--peers) suffix=-peers; define=-DMP_GUESTPORTS_PEERS; source=peers.s ;;
    2:--bootstrap) suffix=-bootstrap; define='-DMP_GUESTPORTS_PEERS -DMP_GUESTPORTS_BOOTSTRAP'; source=peers.s ;;
    *) exit 2 ;;
esac
test -n "$1" || exit 2
here=$(CDPATH='' cd "$(dirname "$0")" && pwd)
cc=${CLANG:-clang}
ld=${LD64:-ld64.lld}
if [ -z "${LD64:-}" ] && ! command -v "$ld" >/dev/null 2>&1; then ld=lld; fi
mkdir -p "$1"
"$cc" -target arm64-apple-macos13.0 -x assembler-with-cpp $define \
       -c "$here/$source" -o "$1/ports$suffix.o"
set -- "$1" -arch arm64 -platform_version macos 13.0 13.0 -no_adhoc_codesign \
       -no_fixup_chains -no_uuid -e _mp_ports "$1/ports$suffix.o" -o "$1/mp-ports$suffix"
out=$1
shift
case "${ld##*/}" in lld|lld-[0-9]*) set -- -flavor darwin "$@" ;; esac
"$ld" "$@"
chmod 644 "$out/mp-ports$suffix"
