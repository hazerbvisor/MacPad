#!/bin/sh
# Host-side Swift and bridge checks. This does not build SwiftUI or test an iPad.
set -eu
cd "$(dirname "$0")/.."
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
swiftc -frontend -parse ipad/MacPadApp.swift ipad/HostReport.swift ipad/GuestCheck.swift ipad/GuestDisplayCheck.swift ipad/LoaderInspection.swift
swiftc -module-cache-path "$temp/module-cache" -warnings-as-errors ipad/HostReport.swift ipad/Tests/CheckHostReport.swift -o "$temp/host"
"$temp/host"

# Compile the same C translation units as the app. The CLI's main() is not linked.
set -- -Idemo -Icpu -Iipc -Iloader -Ischeduler -Imailbox -Iguestdata -Iinstrumentation -Isurfaces
for src in demo/mp_demo.c cpu/mp_cpu.c ipc/mp_ipc.c loader/mp_fixture.c loader/mp_macho.c \
           scheduler/mp_scheduler.c mailbox/mp_mailbox.c guestdata/mp_guestdata.c instrumentation/mp_trace.c \
           surfaces/mp_surface.c surfaces/mp_surface_probe.c guestdisplay/mp_display.c \
           guestinput/mp_input.c ipad/mp_ipad_display.c \
           bootloader/mp_bootloader.c bootloader/mp_bootloader_fd.c; do
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic "$@" -c "$src" -o "$temp/${src##*/}.o"
done
swiftc -module-cache-path "$temp/module-cache" -warnings-as-errors "$@" -import-objc-header ipad/MacPad-Bridging-Header.h \
    ipad/GuestCheck.swift ipad/Tests/CheckGuest.swift "$temp"/*.o -o "$temp/guest"
"$temp/guest"
swiftc -module-cache-path "$temp/module-cache" -warnings-as-errors "$@" -import-objc-header ipad/MacPad-Bridging-Header.h \
    ipad/LoaderInspection.swift ipad/Tests/CheckLoader.swift "$temp"/*.o -o "$temp/loader"
"$temp/loader"
