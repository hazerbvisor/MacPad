#!/usr/bin/env python3
"""Independent structural check of this exact LLD test fixture, never a loader."""
import argparse
import hashlib
from pathlib import Path
import struct


BASE = 0x100000000
ENTRY = 0x1000
PAGE = 0x4000
LINK = PAGE * 2
MAX_FILE = 65536


def require(valid, reason):
    if not valid:
        raise ValueError(reason)


def commands(data):
    magic, cpu, subtype, role, n, size, flags, reserved = struct.unpack_from("<8I", data)
    require((magic, cpu, subtype, role) == (0xFEEDFACF, 0x100000C, 0x81000002, 2)
            and flags == 0x200085 and reserved == 0, "expected ARM64e v1 PIE")
    offset, end = 32, 32 + size
    require(0 < n <= 32 and end <= ENTRY and LINK < len(data) <= MAX_FILE, "bad extent")
    groups = {}
    for _ in range(n):
        tag, length = struct.unpack_from("<II", data, offset)
        require(8 <= length <= end - offset and length % 8 == 0, "bad command span")
        groups.setdefault(tag, []).append(data[offset:offset + length])
        offset += length
    require(offset == end, "command count")
    return groups


def check_segment(cmd, name, offset, access, section, target, size, alignment, attrs):
    require(len(cmd) == 152 and cmd[8:24] == name.ljust(16, b"\0"), "segment name")
    require(struct.unpack_from("<4Q4I", cmd, 24) ==
            (BASE + offset, PAGE, offset, PAGE, access, access, 1, 0), "segment layout")
    require(cmd[72:] == struct.pack("<16s16sQQ8I", section, name, BASE + target, size,
                                    target, alignment, 0, 0, attrs, 0, 0, 0), "section layout")


def verify(data):
    g = commands(data)
    require(len(g.get(0x19, ())) == 4, "segment count")
    zero, text, writable, link = g[0x19]
    require(zero[8:] == struct.pack("<16s4Q4I", b"__PAGEZERO", 0, BASE, 0, 0,
                                    0, 0, 0, 0), "page zero")
    check_segment(text, b"__TEXT", 0, 5, b"__text", ENTRY, 8, 12, 0x80000400)
    check_segment(writable, b"__DATA", PAGE, 3, b"__data", PAGE, 16, 3, 0)
    require(len(link) == 72 and link[8:24] == b"__LINKEDIT".ljust(16, b"\0"), "linkedit")
    vm, mem, file, length, maximum, initial, sections, flags = struct.unpack_from("<4Q4I", link, 24)
    require(vm == BASE + LINK and file == LINK and 0 < length <= mem <= PAGE and
            file + length == len(data) and maximum == initial == 1 and not sections and
            not flags, "linkedit layout")
    require(g.get(0x80000028) == [struct.pack("<IIQQ", 0x80000028, 24, ENTRY, 0)]
            and struct.unpack_from("<II", data, ENTRY) == (0x52800540, 0xD65F03C0),
            "expected LC_MAIN pointing to mov w0, #42; ret")
    require(len(g.get(0x32, ())) == 1 and struct.unpack_from("<3I", g[0x32][0], 8)
            == (1, 0xC0000, 0xC0000), "macOS 12.0 build")

    require(len(g.get(0x80000034, ())) == 1, "expected one LC_DYLD_CHAINED_FIXUPS")
    off, n = struct.unpack("<II", g[0x80000034][0][8:])
    require(LINK <= off and 28 <= n <= len(data) - off, "fixups extent")
    chain = data[off:off + n]
    version, starts, imports, symbols, count, kind, enc = struct.unpack_from("<7I", chain)
    require((version, imports, symbols, count, kind, enc) == (0, n, n, 0, 1, 0)
            and 28 <= starts <= n - 20 and not starts % 4, "fixup table")
    segments, z, t, delta, l = struct.unpack_from("<5I", chain, starts)
    require((segments, z, t, l) == (4, 0, 0, 0) and 20 <= delta <= n - starts - 24
            and not delta % 4, "only __DATA may have starts")
    page = starts + delta
    require(struct.unpack_from("<IHHQIHH", chain, page) == (24, PAGE, 12, PAGE, 0, 1, 0),
            "expected USERLAND24/16 KiB with one page starting at zero")

    # Check all bits, including the 11-bit next stride, both bind bits and high8.
    auth, plain = struct.unpack_from("<QQ", data, PAGE)
    require((auth >> 63, auth >> 62 & 1, auth >> 51 & 2047, auth >> 49 & 3,
             auth >> 48 & 1, auth >> 32 & 65535, auth & 0xFFFFFFFF)
            == (1, 0, 1, 0, 1, 0x1234, ENTRY), "expected IA rebase followed by one slot")
    require(plain == ENTRY, "expected untagged terminal plain rebase")
    return off, off + starts, off + page


def reject_changes(data, offsets):
    off, starts, page = offsets
    bad = [data[:end] for end in (0, 31, ENTRY, PAGE + 15, LINK, len(data) - 1)]
    for i in (0, 4, 8, 11, 12, 16, 20, ENTRY, off, off + 4, off + 16, starts,
              starts + 12, page + 4, page + 6, page + 8, page + 20, page + 22):
        changed = bytearray(data)
        changed[i] ^= 1
        bad.append(changed)
    for bit in range(128):
        changed = bytearray(data)
        changed[PAGE + bit // 8] ^= 1 << (bit % 8)
        bad.append(changed)
    for index, damaged in enumerate(bad):
        try:
            verify(damaged)
        except (ValueError, struct.error):
            continue
        raise ValueError(f"accepted damaged fixture #{index}")
    print(f"PASS: {len(bad)} negative cases, including each bit of both rebases")


def check_dump(dump):
    # LLVM prints key/diversity only for authenticated rebases.
    rows = [s.split() for s in dump.splitlines() if s.strip().startswith("__DATA ")]
    require("12 (DYLD_CHAINED_PTR_ARM64E_USERLAND24)" in dump and rows == [
        "__DATA __data 0x100004000 0x8009123400001000 rebase 0x1234 true IA 0x100001000".split(),
        "__DATA __data 0x100004008 0x0000000000001000 rebase 0x100001000".split(),
    ], "llvm-objdump did not independently confirm both rebases (need llvm-project#234001)")
    print("PASS: llvm-objdump agrees on format, both addresses, target and auth fields")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    parser.add_argument("--dump", type=Path)
    parser.add_argument("--check-rejections", action="store_true")
    args = parser.parse_args()
    try:
        with args.fixture.open("rb") as file:
            data = file.read(MAX_FILE + 1)
        offsets = verify(data)
        if args.dump:
            check_dump(args.dump.read_text())
        if args.check_rejections:
            reject_changes(data, offsets)
        print("PASS: ARM64e v1 MH_EXECUTE, format 12, 16 KiB, no imports, "
              "IA(addr,0x1234) + plain rebases to guest entry +0x1000 (not executed)")
        print("sha256:", hashlib.sha256(data).hexdigest())
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, "fixture: " + str(error) + "\n")


if __name__ == "__main__":
    main()
