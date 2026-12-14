"""Embed one bounded snapshot. Only our exact __text can be fetched."""
import argparse
import hashlib
from pathlib import Path
import struct

ENTRY = 0x1000
LENGTH = 0x498
TEXT_SHA256 = "c961af35bf6537ac72a6aea9ba1ff27a7f8be32becaf51cbfc734a1a7cf4ab90"


def pinned(data):
    # Classic linker emits __TEXT first, with one __text section. Refuse
    # interior entries, altered lengths or an alternate VM/file layout.
    return (0x1C000 + 176 <= len(data) <= 0x20000 and
            struct.unpack_from("<4I", data) == (0xFEEDFACF, 0x100000C, 0x80000002, 7) and
            struct.unpack_from("<II16s", data, 32) == (0x19, 152, b"__TEXT".ljust(16, b"\0")) and
            struct.unpack_from("<16s16sQQI", data, 32 + 72) ==
            (b"__text".ljust(16, b"\0"), b"__TEXT".ljust(16, b"\0"), ENTRY, LENGTH, ENTRY) and
            hashlib.sha256(data[ENTRY:ENTRY + LENGTH]).hexdigest() == TEXT_SHA256)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    args = parser.parse_args()
    try:
        with args.fixture.open("rb") as f:
            data = f.read(0x20001)
    except OSError as exc:
        parser.exit(1, f"selfrebase7: {exc}\n")
    if not pinned(data):
        parser.exit(1, "selfrebase7: expected the original self-rebase7 __text and layout\n")
    for offset in (8, 12, 32, 144, ENTRY, ENTRY + LENGTH - 1):
        bad = bytearray(data)
        bad[offset] ^= 1
        if pinned(bad):
            parser.exit(1, "selfrebase7: mutated code or layout passed the pin\n")

    # Generate only numbers, no paths or arbitrary strings. The C test's
    # metadata census and interpreter both use these same immutable bytes.
    print(f"enum {{ ENTRY = {ENTRY}, END = {ENTRY + LENGTH} }};")
    print(f"static const uint8_t original[{len(data)}] = {{")
    for i in range(0, len(data), 16):
        row = data[i:i + 16]
        if any(row):
            print(f"    [{i}] = " + ", ".join(map(str, row)) + ",")
    print("};")


if __name__ == "__main__":
    main()
