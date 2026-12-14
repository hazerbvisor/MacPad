"""Embed one bounded snapshot. Only our exact __text can be fetched."""
import argparse
import hashlib
from pathlib import Path
import struct

TEXT = 0x1000
# Each code identity has independently fixed entry and operation offsets.
PROFILES = {
    "rebase": (0x498, 0x1000, 0x141C, 0,
               "c961af35bf6537ac72a6aea9ba1ff27a7f8be32becaf51cbfc734a1a7cf4ab90"),
    "seal": (0x4E4, 0x1000, 0x1434, 0x1488,
             "beb72a8996432137b1fdd3b4e031542ffe774200ee07541265d9f50ecacdd227"),
    "call": (0x50C, 0x1018, 0x1454, 0x14A8,
             "7702905f2275cec0c772cff9d6ca777ae6e449ffcb690142748ddda1ec9736d0"),
}


def pinned(data, length, digest):
    # Classic linker emits __TEXT first, with one __text section. Refuse
    # alternate text offsets, altered lengths or an alternate VM/file layout.
    return (0x1C000 + 176 <= len(data) <= 0x20000 and
            struct.unpack_from("<4I", data) == (0xFEEDFACF, 0x100000C, 0x80000002, 7) and
            struct.unpack_from("<II16s", data, 32) == (0x19, 152, b"__TEXT".ljust(16, b"\0")) and
            struct.unpack_from("<16s16sQQI", data, 32 + 72) ==
            (b"__text".ljust(16, b"\0"), b"__TEXT".ljust(16, b"\0"), TEXT, length, TEXT) and
            hashlib.sha256(data[TEXT:TEXT + length]).hexdigest() == digest)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("fixture", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--self-seal7", dest="profile", action="store_const", const="seal")
    mode.add_argument("--self-call7", dest="profile", action="store_const", const="call")
    args = parser.parse_args()
    length, entry, pac, svc, digest = PROFILES[args.profile or "rebase"]
    try:
        with args.fixture.open("rb") as f:
            data = f.read(0x20001)
    except OSError as exc:
        parser.exit(1, f"selfrebase7: {exc}\n")
    if not pinned(data, length, digest):
        parser.exit(1, "selfrebase7: unrecognized __text or layout for the selected fixture\n")
    for offset in (8, 12, 32, 144, TEXT, TEXT + length - 1):
        bad = bytearray(data)
        bad[offset] ^= 1
        if pinned(bad, length, digest):
            parser.exit(1, "selfrebase7: mutated code or layout passed the pin\n")

    # Generate only numbers, no paths or arbitrary strings. The C test's
    # metadata census and interpreter both use these same immutable bytes.
    print(f"enum {{ TEXT = {TEXT}, ENTRY = {entry}, END = {TEXT + length}, "
          f"PAC0 = {pac}, SVC = {svc} }};")
    print(f"static const uint8_t original[{len(data)}] = {{")
    for i in range(0, len(data), 16):
        row = data[i:i + 16]
        if any(row):
            print(f"    [{i}] = " + ", ".join(map(str, row)) + ",")
    print("};")


if __name__ == "__main__":
    main()
