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
# Same original FAT layout as the isolated entry test. Blank the entire
# payload between the header and LINKEDIT: no code or pointer words needed.
python3 -I -B - <<'PY' > "$temp/layout"
from runpy import run_path
import sys
fixture = run_path("entryproof/fixture7.py")
data = bytearray(fixture["fat"]())
start = fixture["OFFSET"] + 2568
end = fixture["OFFSET"] + 8 * fixture["PAGE"]
data[start:end] = bytes(end - start)
sys.stdout.buffer.write(data)
PY
"$temp/loader" "$temp/layout"
