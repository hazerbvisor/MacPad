"""Read the one relocation-free section of our clang-built AArch64 entry."""
import struct
import sys
from pathlib import Path

def extract(path):
    b = Path(path).read_bytes()
    if b[:7] != b"\x7fELF\x02\x01\x01" or struct.unpack_from("<HH", b, 16) != (1, 183):
        raise ValueError("expected an AArch64 ELF64 little-endian object")
    offset, = struct.unpack_from("<Q", b, 40)
    size, count = struct.unpack_from("<HH", b, 58)
    if size != 64 or not 1 <= count <= 32 or offset + count * size > len(b):
        raise ValueError("unexpected section headers")
    text = None
    for i in range(count):
        _, kind, flags, _, start, n = struct.unpack_from("<IIQQQQ", b, offset + i * size)
        if kind in (4, 9):
            raise ValueError("restart entry must have no relocations")
        if not flags & 4:
            continue
        if (text is not None or kind != 1 or flags != 6 or n % 4 or
                not 0 < n <= 1024 or start + n > len(b)):
            raise ValueError("unexpected executable section")
        text = b[start:start+n]
    if text is None:
        raise ValueError("missing executable section")
    return text

if __name__ == "__main__":
    data = extract(sys.argv[1])
    for i in range(0, len(data), 16):
        print("".join(f"0x{x:02x}," for x in data[i:i+16]))
