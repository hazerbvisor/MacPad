"""Check an original LLVM-linked image and replace only its header envelope."""
import argparse
from pathlib import Path
import struct

CPU = (0xFEEDFACF, 0x0100000C, 0)
SEGMENT = 0x19
FIXUPS = 0x80000034
UUID = 0x1B
VERSION = 0x32
ID = struct.pack("<III20s", 0xF, 32, 12, b"/usr/lib/dyld")


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def commands(data):
    h = struct.unpack_from("<8I", data)
    check(h[:4] == CPU + (6,) and not h[7], "expected thin ARM64_ALL MH_DYLIB seed")
    end = 32 + h[5]
    check(0 < h[4] <= 32 and end <= len(data), "bad command span")
    pos = 32
    segments, rest = [], {}
    for _ in range(h[4]):
        tag, n = struct.unpack_from("<II", data, pos)
        check(n >= 8 and not n % 8 and pos+n <= end, "bad command length")
        cmd = data[pos:pos+n]
        if tag == SEGMENT:
            segments.append(cmd)
        else:
            check(tag not in rest and tag in
                  (FIXUPS, 0x80000033, 2, 0xB, 0xD, UUID, VERSION, 0x26, 0x29),
                  "unsupported or duplicate seed command")
            rest[tag] = cmd
        pos += n
    check(pos == end and len(segments) == 4 and
          all(t in rest for t in (2, 0xD, UUID, VERSION, FIXUPS)), "bad seed layout")
    check(len(rest[UUID]) == 24 and any(rest[UUID][8:]), "missing UUID")
    check(len(rest[VERSION]) in (24, 32) and struct.unpack_from("<4I", rest[VERSION], 8) ==
          (1, 0xC0000, 0xC0000, (len(rest[VERSION])-24)//8), "wrong build target")
    return segments, rest, end


def section(data, cmd, name, section_name, perm, flags=0):
    size = 152 if section_name else 72
    check(len(cmd) == size and cmd[8:24] == name.ljust(16, b"\0"), "wrong segment")
    vm, mem, off, n, top, init, count, attr = struct.unpack_from("<4Q4I", cmd, 24)
    check(vm == off and not vm % 4096 and 0 < n <= mem and off+n <= len(data) and
          top == init == perm and attr == flags and count == int(bool(section_name)),
          "invalid segment bounds or permissions")
    if not section_name:
        check(off+n == len(data), "unexpected bytes after linkedit")
        return vm, n
    check(cmd[72:104] == struct.pack("<16s16s", section_name, name), "wrong section")
    addr, size, offset, align, rel, num, kind, a, b, c = struct.unpack_from("<QQ8I", cmd, 104)
    check(vm <= addr == offset and size and addr+size <= off+n and
          not (rel or num or a or b or c), "unexpected relocation or section span")
    if perm == 5:
        check(not vm and align == 10 and not addr % 1024 and not size % 4 and
              kind == 0x80000400, "unexpected __text")
    else:
        check(addr == vm and align == 3 and size == 8 and not kind, "unexpected data word")
    return addr, size


def check_chain(data, cmd, link, slot):
    check(len(cmd) == 16, "invalid fixups command")
    pos, n = struct.unpack_from("<II", cmd, 8)
    check(link[0] <= pos and pos+n <= sum(link), "fixups outside linkedit")
    table = data[pos:pos+n]
    version, starts, imports, symbols, count, fmt, compression = struct.unpack_from("<7I", table)
    check(not (version or count or compression) and fmt == 1 and
          28 <= starts <= imports == symbols == n, "expected import-free chain header")
    segments, text, const, ordinary, linkedit = struct.unpack_from("<5I", table, starts)
    check(segments == 4 and not (text or ordinary or linkedit) and const >= 20,
          "expected one chain in the constant segment")
    size, page, pointer, offset, limit, pages, first = struct.unpack_from("<IHHQIHH", table, starts+const)
    check(size == 24 and starts+const+size <= n and page in (4096, 16384) and
          pointer == 2 and offset == slot and not limit and pages == 1 and not first,
          "expected one terminal untagged DYLD_CHAINED_PTR_64 rebase")
    return pos


def wrap(data):
    segments, extra, end = commands(data)
    entry, text_size = section(data, segments[0], b"__TEXT", b"__text", 5)
    slot, _ = section(data, segments[1], b"__DATA_CONST", b"__const", 3, 0x10)
    marker, _ = section(data, segments[2], b"__DATA", b"__data", 3)
    link = section(data, segments[3], b"__LINKEDIT", None, 1)
    check(end <= entry and entry+text_size <= slot < marker < link[0], "overlapping layout")
    for seg, following in zip(segments, (slot, marker, link[0])):
        check(sum(struct.unpack_from("<2Q", seg, 24)) <= following, "overlapping segments")
    check(struct.unpack_from("<Q", data, slot)[0] == marker and
          struct.unpack_from("<II", data, marker) == (42, 0x41544144), "unexpected pointer or marker")
    fixup = check_chain(data, extra[FIXUPS], link, slot)
    syms, num, strings, length = struct.unpack_from("<4I", extra[2], 8)
    check(link[0] <= syms and 0 < num <= 64 and syms+16*num <= strings and
          strings+length <= len(data), "unexpected symbol table")
    found = []
    for i in range(num):
        index, kind, sect, _, value = struct.unpack_from("<IBBHQ", data, syms+16*i)
        if data[strings+index:strings+length].startswith(b"_mp_rebase\0"):
            found.append((kind, sect, value))
    check(found == [(0xF, 1, entry)], "wrong _mp_rebase entry")
    # The original symbol table is an oracle, not part of the loader API.
    thread = struct.pack("<IIII256xQ8x", 5, 288, 6, 68, entry)
    cmds = segments + [extra[VERSION], extra[UUID], ID, thread, extra[FIXUPS]]
    block = b"".join(cmds)
    header = struct.pack("<8I", *CPU, 7, len(cmds), len(block), 1, 0)
    check(len(header)+len(block) <= entry, "envelope overlaps linked code")
    result = (header+block).ljust(entry, b"\0") + data[entry:]
    print(f"PASS: original MH_DYLINKER entry={entry:#x} text-size={text_size:#x} "
          f"slot={slot:#x} marker={marker:#x} chained={fixup:#x}")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("seed", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        args.output.write_bytes(wrap(args.seed.read_bytes()))
    except (ValueError, OSError, struct.error) as error:
        parser.exit(1, f"self-rebase: {error}\n")


if __name__ == "__main__":
    main()
