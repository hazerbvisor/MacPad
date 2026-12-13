#!/bin/sh
# Portable smoke test; this is NOT an Xcode build, iPad test, or Metal test on Linux.
set -eu
cd "$(dirname "$0")"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
swiftc -frontend -parse MacPadApp.swift HostReport.swift
swiftc -warnings-as-errors HostReport.swift Tests/CheckHostReport.swift -o "$temp/check"
"$temp/check"
