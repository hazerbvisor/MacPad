#!/usr/bin/env python3
"""Check the original ARM64e v0 dylinker fixture only. Does not map or run."""
import argparse
import hashlib
from pathlib import Path
import struct

from collections import namedtuple

PAGE = 0x4000
LIMIT = 0x100000
SEGMENT = namedtuple("Segment", "name va size off length maxprot initprot")
SECTION = namedtuple("Section", "name va size off flags")


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def inside(a, n, start, length):
    return start <= a and 0 < n <= length and a - start <= length - n


def commands(data):
    magic, cpu, subtype, role, count, size, flags, reserved = struct.unpack_from("<8I", data)
    require((magic, cpu, subtype, role, reserved) == (0xFEEDFACF, 0x100000C, 0x80000002, 7, 0),
            "expected thin ARM64e v0 MH_DYLINKER; no header rewriting")
    end = 32 + size
    require(0 < count <= 32 and end <= min(PAGE, len(data)), "load command extent")
    groups, offset = {}, 32
    for _ in range(count):
        tag, length = struct.unpack_from("<II", data, offset)
        require(8 <= length <= end - offset and length % 8 == 0, "load command span")
        groups.setdefault(tag, []).append(data[offset:offset + length])
        offset += length
    require(offset == end, "load command count")
    return groups


def get_one(groups, tag):
    require(len(groups.get(tag, ())) == 1, f"expected one load command {tag:#x}")
    return groups[tag][0]


def segments(data, groups):
    segs, code, slots = [], [], []
    for cmd in groups.get(0x19, ()):
        name, va, size, off, length, maximum, initial, n, flags = struct.unpack_from("<16s4Q4I", cmd, 8)
        name = name.rstrip(b"\0")
        require(name and len(cmd) == 72 + n * 80 and n <= 16, "segment section extent")
        require(0 <= length <= size and off + length <= len(data) and va + size < 2**64,
                "segment size")
        for other in segs:
            require(size == 0 or other.size == 0 or va >= other.va + other.size or
                    other.va >= va + size, "overlapping VM segments")
            require(length == 0 or other.length == 0 or off >= other.off + other.length or
                    other.off >= off + length, "overlapping file segments")
        seg = SEGMENT(name, va, size, off, length, maximum, initial)
        segs.append(seg)
        for i in range(n):
            sec, segname, addr, size_, file, align, reloc, relocn, attr = struct.unpack_from(
                "<16s16sQQ5I", cmd, 72 + 80 * i)
            require(segname.rstrip(b"\0") == name, "section belongs to wrong segment")
            sec = SECTION(sec.rstrip(b"\0"), addr, size_, file, attr)
            if (name, sec.name, maximum, initial) == (b"__TEXT", b"__text", 5, 5):
                code.append((seg, sec))
            if not initial & 4 and maximum & 2 and (attr & 0xFF) == 0:
                slots.append((seg, sec))
    require(0 < len(segs) <= 16 and len(code) == 1, "expected one RX code section")
    return segs, code[0], slots


def check_main(data, text, main, pc):
    require(text.off == 0 and main.va == pc and main.size == 8 and pc % 4 == 0 and
            main.off == pc - text.va and inside(main.off, 8, text.off, text.length) and
            struct.unpack_from("<II", data, main.off) == (0x52800540, 0xD65F03C0),
            "thread PC must be exactly the fixture test function")
    return pc - text.va


# LC_UNIXTHREAD PC, __text size, SHA-256 of the assembled instructions.
GUESTS = {
    "--self-rebase7": (0x1000, 1176, "c961af35bf6537ac72a6aea9ba1ff27a7f8be32becaf51cbfc734a1a7cf4ab90"),
    "--self-seal7": (0x1000, 1252, "beb72a8996432137b1fdd3b4e031542ffe774200ee07541265d9f50ecacdd227"),
    "--self-call7": (0x1018, 1292, "7702905f2275cec0c772cff9d6ca777ae6e449ffcb690142748ddda1ec9736d0"),
}


def check_rebaser(data, groups, segs, text, main, pc, guest):
    # Check our exact position-independent code, not a linker-dependent UUID,
    # command order or signature. This is not image admission or a trust check.
    entry, length, digest = GUESTS[guest]
    require(text.va == text.off == 0 and pc == entry and main.va == main.off == 0x1000 and
            main.size == length and inside(main.off, main.size, 0, text.length) and
            hashlib.sha256(data[main.off:main.off + main.size]).hexdigest() == digest,
            "expected the exact self-rebasing guest entry")
    require([s.va for s in segs] == [n * PAGE for n in (0, 1, 2, 4, 5, 6, 7)] and
            [s.size for s in segs] == [n * PAGE for n in (1, 1, 2, 1, 1, 1, 1)] and
            all(s.va == s.off for s in segs), "unexpected guest page layout")
    start, size = struct.unpack("<II", get_one(groups, 0x80000034)[8:])
    require(size == 176 and
            struct.unpack_from("<7I", data, start) == (0, 32, 168, 168, 0, 1, 0) and
            struct.unpack_from("<8I", data, start + 32) == (7, 0, 32, 56, 88, 112, 0, 0),
            "unexpected self-rebase starts layout")
    for delta, width in ((32, 24), (56, 26), (88, 24), (112, 24)):
        require(struct.unpack_from("<I", data, start + 32 + delta)[0] == width,
                "unexpected self-rebase segment record length")
    return main.va  # --self-call7 targets a different function than the thread entry.


def rebases(value, target):
    """Check entire chain word, including discriminator, key and high8."""
    auth = value >> 63
    bind = (value >> 62) & 1
    stride = (value >> 51) & 0x7FF
    if auth:
        require(not bind and value & 0xFFFFFFFF == target and (value >> 32) & 0x7FFFF == 0x11234,
                "expected IA address diversity 0x1234 rebase")
    else:
        require(not bind and value & ((1 << 51) - 1) == target, "expected plain untagged rebase")
    return auth, stride


def check_fixups(data, groups, segs, text, slots, target, profile7):
    linkedit = [s for s in segs if s.name == b"__LINKEDIT"]
    require(len(linkedit) == 1 and linkedit[0].initprot == linkedit[0].maxprot == 1, "expected read-only LINKEDIT")
    start, size = struct.unpack("<II", get_one(groups, 0x80000034)[8:])
    require(size >= 28 and inside(start, size, linkedit[0].off, linkedit[0].length), "fixups extent")
    blob = data[start:start + size]
    version, starts, imports, symbols, count, fmt, sfmt = struct.unpack_from("<7I", blob)
    require((version, count, fmt, sfmt) == (0, 0, 1, 0) and
            28 <= starts <= imports <= symbols <= len(blob) and not starts % 4, "fixup table")

    nsegs, = struct.unpack_from("<I", blob, starts)
    require(nsegs == len(segs) and nsegs * 4 + 4 <= imports - starts,
            "chained segment count")
    expected_pages = [0, 1, 2, 1, 1, 0, 0] if profile7 else None
    expected_slots = [(0, 0x4000), (1, 0x8000), (1, 0xC000), (0, 0x10000), (0, 0x14000)] if profile7 else [(1, 0x4000), (0, 0x4008)]
    seen = set()
    ranges = []
    results = []
    for i, seg in enumerate(segs):
        delta, = struct.unpack_from("<I", blob, starts + 4 + i * 4)
        if not delta:
            require(expected_pages is None or not expected_pages[i], "missing chain starts")
            continue
        off = starts + delta
        require(4 + 4 * nsegs <= delta and inside(off, 22, starts, imports - starts),
                "segment starts offset")
        width, page, pointer, vm, maxptr, pages = struct.unpack_from("<IHHQIH", blob, off)
        require((page, pointer, vm, maxptr) == (PAGE, 12, seg.va - text.va, 0) and
                0 < pages <= 16 and (expected_pages is None or pages == expected_pages[i]) and
                22 + 2 * pages <= width and
                inside(off, width, starts, imports - starts), "expected bounded USERLAND24 starts")
        require(all(off >= b or a >= off + width for a, b in ranges), "overlapping starts")
        ranges.append((off, off + width))
        for j in range(pages):
            rel, = struct.unpack_from("<H", blob, off + 22 + j * 2)
            if rel == 0xFFFF:
                continue
            while True:
                displacement = j * PAGE + rel
                va = seg.va + displacement
                location = seg.off + displacement
                require(rel % 8 == 0 and 0 <= rel <= PAGE - 8 and va not in seen and
                        len(seen) < len(expected_slots) and inside(location, 8, seg.off, seg.length) and
                        any(s == seg and inside(va, 8, sec.va, sec.size) and
                            location - sec.off == va - sec.va for s, sec in slots),
                        "invalid data fixup slot")
                seen.add(va)
                word, = struct.unpack_from("<Q", data, location)
                auth, stride = rebases(word, target)
                results.append((auth, va - text.va))
                if not stride:
                    break
                rel += stride * 8
    require(results == expected_slots if profile7 else sorted(a for a, _ in results) == [0, 1],
            "did not find the exact distinct fixture rebases")
    return results


def verify(data, profile7, guest=None):
    require(len(data) <= LIMIT, "fixture exceeds size limit")
    groups = commands(data)
    require(not any(tag in groups for tag in (0x80000028, 0xE, 0xC, 0x80000018, 0x8000001F,
                                              0x20, 0x80000023)), "unexpected main or dylib command")
    identity = get_one(groups, 0xF)
    name, = struct.unpack_from("<I", identity, 8)
    require(12 <= name < len(identity) and identity[name:].rstrip(b"\0") == b"/usr/lib/dyld" and
            identity[-1] == 0, "invalid LC_ID_DYLINKER")
    thread = get_one(groups, 0x5)
    require(len(thread) == 288 and struct.unpack_from("<II", thread, 8) == (6, 68),
            "invalid ARM_THREAD_STATE64")
    pc, = struct.unpack_from("<Q", thread, 272)
    require(thread[16:272] == bytes(256) and thread[280:] == bytes(8), "unexpected initial thread state")
    segs, (text, main), slots = segments(data, groups)
    if guest:
        profile7 = True
        target = check_rebaser(data, groups, segs, text, main, pc, guest)
    else:
        target = check_main(data, text, main, pc)
    if profile7:
        expected = [b"__TEXT", b"__DATA_CONST", b"__AUTH_CONST", b"__DATA",
                    b"__DATA_DIRTY", b"__TPRO_CONST", b"__LINKEDIT"]
        require([seg.name for seg in segs] == expected, "unexpected fixture segment order")
    return segs, pc, target, check_fixups(data, groups, segs, text, slots, target, profile7)


def cli():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path)
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--profile7", action="store_true")
    for mode in GUESTS:
        profile.add_argument(mode, action="store_const", dest="guest", const=mode)
    args = parser.parse_args()
    try:
        with args.fixture.open("rb") as f:
            data = f.read(LIMIT + 1)
        segs, pc, target, records = verify(data, args.profile7, args.guest)
        print(f"PASS: thin ARM64e v0 MH_DYLINKER, LC_UNIXTHREAD PC={pc:#x}, "
              f"LC_ID_DYLINKER, {len(segs)} segments, USERLAND24, 16 KiB, zero imports")
        for auth, offset in records:
            print(f"rebase: {'IA(addr,0x1234)' if auth else 'plain'} +{offset:#x} -> +{target:#x}")
        print("sha256:", hashlib.sha256(data).hexdigest())
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"original dylinker fixture: {error}\n")


if __name__ == "__main__":
    cli()
