#!/usr/bin/env python3
"""Build or inspect our own test input only. Never open or run a system dyld."""
import argparse
from pathlib import Path
import struct

CPU = (0xFEEDFACF, 0x100000C, 0)
ENTRY = 0x400  # _mp_start has 1024-byte alignment in the SDK-free seed.
ID = struct.pack("<III20s", 0xF, 32, 12, b"/usr/lib/dyld")
# ARM_THREAD_STATE64: x[29], FP, LR, SP, PC, CPSR, padding.
THREAD = struct.pack("<IIII256xQ8x", 5, 288, 6, 68, ENTRY)


def check(valid, message):
    if not valid:
        raise ValueError(message)


def commands(data, kind):
    h = struct.unpack_from("<8I", data)
    check(h[:4] == CPU + (kind,) and not h[7], "unexpected Mach-O header")
    end = 32 + h[5]
    check(0 < h[4] <= 32 and end <= ENTRY <= len(data), "bad command span")
    offset = 32
    result = []
    for _ in range(h[4]):
        tag, n = struct.unpack_from("<II", data, offset)
        check(n >= 8 and not n % 8 and offset + n <= end, "bad command size")
        result.append((tag, data[offset:offset+n]))
        offset += n
    check(offset == end, "wrong command count")
    return result


def layout(data, cmds):
    segments = [b for t, b in cmds if t == 0x19]
    versions = [b for t, b in cmds if t == 0x32]
    check(len(segments) == 2 and len(versions) == 1, "unexpected image layout")
    text, link = segments
    version = versions[0]
    check(len(version) in (24, 32) and struct.unpack_from("<IIII", version, 8) ==
          (1, 0xc0000, 0xc0000, (len(version)-24)//8), "expected macOS 12 build")
    check(len(text) == 152 and text[8:24] == b"__TEXT".ljust(16, b"\0") and
          struct.unpack_from("<4Q4I", text, 24) == (0, 16384, 0, 16384, 5, 5, 1, 0),
          "unexpected __TEXT segment")
    check(text[72:104] == struct.pack("<16s16s", b"__text", b"__TEXT"), "bad code section")
    check(struct.unpack_from("<4I", text, 136) == (0x80000400, 0, 0, 0),
          "expected only pure instruction flags")
    addr, size, offset, align, reloc, count = struct.unpack_from("<QQ4I", text, 104)
    check(addr == offset == ENTRY and align == 10 and not reloc and not count and
          size > 0 and not size % 4 and ENTRY + size <= 16384, "unexpected code bounds")
    check(len(link) == 72 and link[8:24] == b"__LINKEDIT".ljust(16, b"\0"), "bad __LINKEDIT")
    addr, mem, off, n, maximum, initial, sections, flags = struct.unpack_from("<4Q4I", link, 24)
    check(addr == off == 16384 and 0 < n <= mem and off + n == len(data) and
          maximum == initial == 1 and not sections and not flags, "unexpected __LINKEDIT extent")
    return text + link + version + ID + THREAD


def linked_commands(data, kind):
    cmds = commands(data, kind)
    allowed = {0x19, 0x80000022, 2, 0xB, 0x32, 0x26, 0x29}
    allowed.update({0xD} if kind == 6 else {0xE, 0x80000028})
    check(all(t in allowed for t, _ in cmds), "unexpected linked command")
    infos = [b for t, b in cmds if t == 0x80000022]
    check(len(infos) == 1 and len(infos[0]) == 48 and not any(infos[0][8:40]),
          "image requires fixups")
    return cmds


def app_code(data):
    cmds = linked_commands(data, 2)
    entries = [b for t, b in cmds if t == 0x80000028]
    texts = [b for t, b in cmds if t == 0x19 and b[8:24] == b"__TEXT".ljust(16, b"\0")]
    check(len(entries) == len(texts) == 1 and len(texts[0]) == 152 and
          texts[0][72:104] == struct.pack("<16s16s", b"__text", b"__TEXT"),
          "expected one app entry and text section")
    size, offset = struct.unpack_from("<QI", texts[0], 112)
    check(0 < offset < 4096 and not offset % 4 and 0 < size <= len(data)-offset and
          not size % 4 and entries[0][8:] == struct.pack("<QQ", offset, 0),
          "LC_MAIN must point to the first app instruction")
    return offset, data[offset:offset+size]


def wrap(seed):
    # LLVM LLD 21 accepts -dylinker but emits MH_EXECUTE with a warning.
    # Retain the linked segments, build command and all bytes starting at __text;
    # replace only the header envelope of our single-symbol, import-free seed.
    cmds = linked_commands(seed, 6)
    syms = [b for t, b in cmds if t == 2]
    check(len(syms) == 1, "missing symbol table")
    off, n, strings, length = struct.unpack_from("<4I", syms[0], 8)
    check(n <= 64 and strings + length <= len(seed), "invalid symbols")
    entries = []
    for i in range(n):
        index, kind, sect, _, value = struct.unpack_from("<IBBHQ", seed, off + 16 * i)
        if seed[strings+index:strings+length].startswith(b"_mp_start\0"):
            entries.append((kind, sect, value))
    check(entries == [(0xF, 1, ENTRY)], "unexpected _mp_start")
    body = layout(seed, cmds)
    header = struct.pack("<8I", *CPU, 7, 5, len(body), 1, 0)
    check(len(header) + len(body) <= ENTRY, "header would overwrite code")
    return (header + body).ljust(ENTRY, b"\0") + seed[ENTRY:]


def verify(data):
    cmds = commands(data, 7)
    body = layout(data, cmds)
    check(len(cmds) == 5 and struct.unpack_from("<I", data, 24)[0] == 1 and
          data[32:ENTRY] == body.ljust(ENTRY-32, b"\0"), "unexpected startup envelope")


def check_rejections(data):
    # Exercise our own envelope checker. The C mapper has independent tests.
    thread = 32 + struct.unpack_from("<I", data, 20)[0] - len(THREAD)
    identity = thread - len(ID)
    offsets = [0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 32+56, 32+60, 32+104,
               identity, identity+8, identity+12, identity+31, thread, thread+4,
               thread+8, thread+12, thread+16, thread+264, thread+272,
               thread+280, thread+287]
    bad = [data[:pos] for pos in (0, 31, ENTRY-1, ENTRY, 16384, len(data)-1)]
    for offset in offsets:
        changed = bytearray(data)
        changed[offset] ^= 1
        bad.append(changed)
    for i, sample in enumerate(bad):
        try:
            verify(sample)
        except (ValueError, struct.error):
            continue
        raise ValueError(f"malformed envelope case {i} was accepted")
    print(f"PASS: {len(bad)} malformed startup envelopes rejected")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-rejections", action="store_true")
    parser.add_argument("--apps", nargs=2, type=Path, metavar=("APP", "PADDED_APP"))
    parser.add_argument("--wrap", type=Path, metavar="PRIVATE_LLD_SEED")
    parser.add_argument("fixture", type=Path)
    args = parser.parse_args()
    try:
        data = wrap(args.wrap.read_bytes()) if args.wrap else args.fixture.read_bytes()
        verify(data)
        if args.apps:
            (first, a), (second, b) = [app_code(path.read_bytes()) for path in args.apps]
            check(first != second and a == b, "expected identical code at distinct LC_MAIN offsets")
            print(f"PASS: identical guest app code at LC_MAIN offsets {first:#x} and {second:#x}")
        if args.check_rejections:
            check_rejections(data)
        if args.wrap:
            args.fixture.write_bytes(data)
        print("PASS: original arm64 MH_DYLINKER, LC_ID_DYLINKER /usr/lib/dyld, "
              "LC_UNIXTHREAD 6/68, unslid PC=0x400")
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, "fixture: " + str(error) + "\n")


if __name__ == "__main__":
    main()
