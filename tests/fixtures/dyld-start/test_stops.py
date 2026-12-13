"""Check first stops of the original loader-transfer probe, never system files."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from fixture import ENTRY, app_code, verify


def words(*instructions):
    return struct.pack("<" + "I" * len(instructions), *instructions)


def main(harness, directory, clock_directory=None):
    directory = Path(directory)
    loader = (directory / "mp-dyld").read_bytes()
    verify(loader)
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        app_path = Path(tmp) / "app"
        loader_path = Path(tmp) / "loader"

        options = []

        def check(image, offset, patch, cause, *, delta=0, calls=0, outside=False):
            nonlocal cases
            a, d = bytearray(app), bytearray(loader)
            target = d if image == "loader" else a
            target[offset:offset + len(patch)] = patch
            app_path.write_bytes(a)
            loader_path.write_bytes(d)
            result = subprocess.run([harness, *options, app_path, loader_path],
                                    capture_output=True, timeout=10)
            location = "outside" if outside else f"{image}+{offset+delta:#x}"
            expected = (f"loader transfer: {cause} at {location}, "
                        f"checked calls={calls}\n").encode()
            if result.returncode != 1 or result.stdout or result.stderr != expected:
                raise ValueError(f"{cause} expected {expected!r}, got {result!r}")
            cases += 1

        app = (directory / "mp-app").read_bytes()
        svc, bad = 0xD4001001, 0  # svc #0x80, permanently undefined
        check("loader", ENTRY, words(bad, svc), "unsupported-instruction")
        check("loader", ENTRY, words(svc, bad), "unsupported-indirect")
        # The 1024th step branches from ENTRY+4 back to ENTRY. Report its
        # source, not the unexecuted resume address.
        check("loader", ENTRY, words(0x14000001, 0x17FFFFFF),
              "budget-last-retired", delta=4)
        check("loader", ENTRY, words(0xD61F0000), "fetch-fault", outside=True)  # br x0
        check("loader", ENTRY, words(0xD61F0020), "cpu-fault")  # br x1, unaligned
        check("loader", ENTRY, words(0xF9400000), "read-fault")  # ldr x0,[x0]
        check("loader", ENTRY, words(0xF9000000), "write-fault")  # str x0,[x0]
        for name in ("mp-app", "mp-app-padded"):
            app = (directory / name).read_bytes()
            entry, code = app_code(app)
            first = entry + code.index(words(svc))
            last = entry + code.rindex(words(svc))
            check("app", entry, words(bad), "unsupported-instruction")
            check("app", entry, words(0xD65F03C0), "unexpected-return")
            check("app", entry, words(0xD2800010 | (123 << 5), svc, bad),
                  "unsupported-bsd", delta=4)
            check("app", entry, words(0x12800010, svc, bad),  # movn w16,#0
                  "unsupported-mach", delta=4)
            check("app", entry, words(0x52B00010, svc, bad),  # movz w16,#0x8000,lsl #16
                  "unsupported-platform", delta=4)
            check("app", entry, words(0xD2800010 | (20 << 5), svc, bad),
                  "unexpected-service-result", delta=4)
            check("app", first + 4, words(bad), "unsupported-instruction", calls=1)
            check("app", last - 4, words(0xD2800010), "unsupported-indirect",
                  delta=4, calls=1)
        if clock_directory:
            # Neither the stock loader nor the stock profile can satisfy
            # the opt-in pre-entry handshake by itself.
            options = ["--boot-clock"]
            check("app", entry, b"", "missing-loader-trace")
            loader = (Path(clock_directory) / "mp-dyld").read_bytes()
            verify(loader)
            sample = loader.index(words(0x12800050, svc), ENTRY)
            marker = loader.index(words(0xD2801670, svc), sample)
            gate = loader.index(words(0xB941012A), sample)
            setup = loader.index(words(0xD2980009), ENTRY)
            options = []
            check("loader", setup + 12, b"", "read-fault")
            options = ["--boot-clock"]
            check("loader", sample, words(0x92800050), "unsupported-mach", delta=4)
            check("loader", sample, words(0xD2800290), "unsupported-bsd", delta=4)
            check("loader", gate, words(0xF940812A), "read-fault")  # wrong width
            check("loader", gate, words(0xB901012A), "write-fault")
            check("loader", gate, words(0x5280002A), "trace-mismatch",
                  delta=marker+4-gate)  # replaced status read with constant
            check("loader", gate - 4, words(0xD2800013), "clock-mismatch",
                  delta=marker+8-gate)
            check("loader", gate + 8, words(0x528006A0), "trace-mismatch",
                  delta=marker-4-gate)  # wrong event within DBG_DYLD
            check("loader", marker, words(0xD2801690), "unsupported-bsd", delta=4)
            check("loader", marker+8, words(svc), "unsupported-bsd")  # twice
            check("app", entry, words(0x12800050, svc), "unsupported-mach", delta=4)
            check("app", entry, loader[setup:setup+16], "read-fault", delta=12)
    print(f"PASS: {cases} first stops reported at image-relative PCs or outside text")


if __name__ == "__main__":
    main(*sys.argv[1:])
