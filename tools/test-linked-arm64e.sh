#!/bin/sh
# Reproduce the ARM64e fixture check on Ubuntu 24.04 amd64. No installation.
# Optional argument: a directory of already downloaded, unmodified .debs.
set -eu
if [ "$#" -gt 1 ]; then
    echo "usage: $0 [LOCAL_DEB_DIRECTORY]" >&2
    exit 2
fi
if [ "$(uname -sm)" != 'Linux x86_64' ]; then
    echo "Pinned packages are for Linux x86_64; use fixtures/arm64e/build.sh with local LLVM elsewhere." >&2
    exit 1
fi
export LC_ALL=C
tmp=$(mktemp -d)
tmp=$(CDPATH='' cd "$tmp" && pwd)
trap 'rm -rf "$tmp"' EXIT
debs=${1:-}
# apt.llvm.org/noble/dists/llvm-toolchain-noble/InRelease, 2026-12-09
# Verified signer 6084F3CF814B57C1CF12EFD515CF4D18AF4F7421; amd64 Packages.gz
# SHA256 e5211df300d6dd4697614a2e67af7f400893fbd869550e0bebb9b1b915ad91fa.
# Pin all three to one revision containing llvm-project#234001 and #234002.
# If the nightly rotates out, refresh hashes from a verified signed index,
# not from downloaded .debs. Never fall back to a different system linker.
version=24~++20261208082150+5fcc881f8abb-1~exp1~20261208202203.1981
pool=https://apt.llvm.org/noble/pool/main/l/llvm-toolchain-snapshot
fetch() {
    file="${1}_${version}_amd64.deb"
    if [ -n "$debs" ]; then
        cp -- "$debs/$file" "$tmp/$file"
    else
        curl --fail --silent --show-error --proto '=https' --retry 2 \
            --connect-timeout 15 --max-time 120 "$pool/$file" -o "$tmp/$file"
    fi
    (cd "$tmp" && printf '%s  %s\n' "$2" "$file" | sha256sum --check -)
    dpkg-deb --extract "$tmp/$file" "$tmp/llvm"
}
fetch libllvm24 e0b3ab092af0e89262bfcd0fcfac65845ed2fa22529a9c6a975bf70a9e3f84cd
fetch lld-24 c345d92013942b19ff35bfa61dce13ac35b53ac5a17e5bf52c7b9ac61749ff99
fetch llvm-24 b6b8d22931099fb9974d79b681b63352e1573bb7d2c989a9fb16d727e47f40a4

CDPATH='' cd "$(dirname "$0")/.."
(
    bin="$tmp/llvm/usr/lib/llvm-24/bin"
    export LD_LIBRARY_PATH="$tmp/llvm/usr/lib/x86_64-linux-gnu"
    export LLVM_MC="$bin/llvm-mc" LD64="$bin/ld64.lld" LLVM_OBJDUMP="$bin/llvm-objdump"
    "$LD64" --version
    sh fixtures/arm64e/build.sh build/arm64e
    "$LLVM_OBJDUMP" --macho --chained-fixups --dyld-info build/arm64e/mp-arm64e
)
sh reloc12/test.sh build/arm64e/mp-arm64e
