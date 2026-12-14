#!/usr/bin/env python3
"""Extract one interpreter test word from our exact pinned linker output."""
import argparse
import hashlib
from pathlib import Path
import struct

# Fixed before reading the input. No option can select another identity.
SIZE = 116008
SHA256 = "f04cab3cdd3e93ddb1448701d9f9b5585e2aef4a4e92e1adda8c0ef495c1228a"


def word_offset(data):
    magic, cpu, subtype, role, count, span = struct.unpack_from("<6I", data)
    if (magic, cpu, subtype, role, count, span) != (0xfeedfacf, 0x100000c, 0x80000002, 7, 20, 1576):
        raise ValueError("unexpected pinned Mach-O header")
    if (struct.unpack_from("<II16sQQQQII", data, 32) !=
            (0x19, 152, b"__TEXT".ljust(16, b"\0"), 0, 0x4000, 0, 0x4000, 5, 5)):
        raise ValueError("unexpected pinned RX mapping")
    sect, seg, addr, length, fileoff = struct.unpack_from("<16s16sQQI", data, 32+72)
    if (sect.rstrip(b"\0"), seg.rstrip(b"\0"), addr, length, fileoff) != (
            b"__text", b"__TEXT", 0x1000, 8, 0x1000):
        raise ValueError("unexpected pinned code section")
    offset, end, entry = 32, 32 + span, None
    for _ in range(count):
        cmd, size = struct.unpack_from("<II", data, offset)
        if not 8 <= size <= end - offset or size % 8:
            raise ValueError("unexpected pinned command extent")
        if cmd == 5:  # LC_UNIXTHREAD, ARM_THREAD_STATE64.
            if entry is not None or size != 288 or struct.unpack_from("<II", data, offset+8) != (6, 68):
                raise ValueError("unexpected pinned thread state")
            entry, = struct.unpack_from("<Q", data, offset+272)
        offset += size
    if offset != end or entry != addr:
        raise ValueError("unexpected pinned entry")
    # Known linker's RX __text starts at 0x1000, PC == file offset.
    return fileoff


def extract(data, get_offset):
    if len(data) != SIZE or hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError("not the exact seven-segment MacPad test fixture")
    offset = get_offset(data)
    return offset, data[offset:offset+4]


def negative_controls(data, entry):
    variants = [data[:-1], data + b"\0"]
    for offset in (8, 12, 32, entry, entry+4, 0x4000, 0x8000, 0xc000,
                   0x10000, 0x14000, 0x18000, 0x1c000, len(data)-1):
        bad = bytearray(data)
        bad[offset] ^= 1
        variants.append(bad)

    def unreachable(_):
        raise RuntimeError("identity check must reject before reading metadata")

    for bad in variants:
        try:
            extract(bad, unreachable)
        except ValueError:
            continue
        raise RuntimeError("altered loader passed the identity check")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    args = parser.parse_args()
    try:
        with args.fixture.open("rb") as stream:
            # Verify and copy the unchanged word from these same immutable
            # bytes. No second open, guest memory mapping, or relocation.
            data = stream.read(SIZE+1)
        offset, word = extract(data, word_offset)
        if word != struct.pack("<I", 0x52800540):  # Predicate, never the fetch source.
            raise ValueError("unexpected pinned MOV W0,#42")
        negative_controls(data, offset)
        print(f"#define ENTRY_OFFSET 0x{offset:x}")
        print("static const uint8_t entry_word[4] = {" +
              ", ".join(f"0x{byte:02x}" for byte in word) + "};")
    except (OSError, ValueError, RuntimeError, struct.error) as exc:
        parser.exit(1, f"pinned fixture: {exc}\n")


if __name__ == "__main__":
    main()
