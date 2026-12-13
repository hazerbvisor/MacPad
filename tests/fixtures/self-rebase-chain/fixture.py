"""Keep the seed's linked code, raw chain and non-pointer bytes unmodified."""
from pathlib import Path
import runpy
import struct
import sys

# Reuse only the checked header/section reader of the one-slot fixture.
base = runpy.run_path(str(Path(__file__).resolve().parents[1] / "self-rebase" / "fixture.py"))
check, section, commands = (base[k] for k in ("check", "section", "commands"))


def data_section(cmd, seg, name, flags, size):
    check(len(cmd) == 152 and cmd[8:24] == seg.ljust(16, b"\0") and
          cmd[72:104] == struct.pack("<16s16s", name, seg), "wrong data section")
    vm, mem, off, n, top, init, count, attrs = struct.unpack_from("<4Q4I", cmd, 24)
    check(vm == off and not off % 4096 and size <= n <= mem and
          top == init == 3 and count == 1 and attrs == flags and
          struct.unpack_from("<2Q8I", cmd, 104) == (vm, size, off, 3, 0, 0, 0, 0, 0, 0),
          "unexpected data layout")
    return vm


def build(seed, spaced):
    segs, extra, end = commands(seed)
    entry, text_size = section(seed, segs[0], b"__TEXT", b"__text", 5)
    slot = data_section(segs[1], b"__DATA_CONST", b"__const", 0x10, 56 if spaced else 40)
    marker = data_section(segs[2], b"__DATA", b"__data", 0, 16)
    link, length = section(seed, segs[3], b"__LINKEDIT", None, 1)
    check(end <= entry and entry+text_size <= slot < marker < link, "overlapping layout")
    for seg, following in zip(segs, (slot, marker, link)):
        check(sum(struct.unpack_from("<2Q", seg, 24)) <= following, "overlapping segments")
    check(struct.unpack_from("<4I", seed, marker) == (17, 0x41414141, 25, 0x42424242),
          "wrong marker pair")
    sym, count, strings, size = struct.unpack_from("<4I", extra[2], 8)
    check(link <= sym and 0 < count <= 64 and sym+16*count <= strings and
          strings+size <= len(seed), "wrong symbol table")
    rows = (struct.unpack_from("<IBBHQ", seed, sym+16*i) for i in range(count))
    check([(kind, sect, addr) for index, kind, sect, _, addr in rows
           if seed[strings+index:strings+size].startswith(b"_mp_walk\0")] ==
          [(0xF, 1, entry)], "wrong entry symbol")

    # Independent build oracle: expected layout comes from the source variant,
    # not an offset supplied by the guest or a patched synthetic pointer.
    first, second = (16, 40) if spaced else (8, 24)
    chain = extra[base["FIXUPS"]]
    start, n = struct.unpack_from("<II", chain, 8)
    check(len(chain) == 16 and link <= start and start+n <= link+length and
          n == 80 and length < 4096, "unexpected table span")
    table = seed[start:start+n]
    v, starts, *tail = struct.unpack_from("<7I", table)
    check(not v and starts == 32 and not any(table[28:32]) and tail == [n, n, 0, 1, 0],
          "expected import-free chain header")
    count, text, rel, ordinary, linkedit = struct.unpack_from("<5I", table, starts)
    check(count == 4 and not (text or ordinary or linkedit) and rel == 24 and
          not any(table[starts+20:starts+24]), "unexpected segment starts")
    size, page, fmt, off, limit, pages, offset = struct.unpack_from("<IHHQIHH", table, starts+rel)
    check(size == 24 and page in (4096, 16384) and fmt == 2 and off == slot and
          not limit and pages == 1 and offset == first, "wrong chained page")
    check(struct.unpack_from("<Q", seed, slot+first)[0] ==
          (marker | (((second-first)//4) << 51)) and
          struct.unpack_from("<Q", seed, slot+second)[0] == marker+8,
          "unexpected raw rebase words")
    thread = struct.pack("<IIII256xQ8x", 5, 288, 6, 68, entry)
    cmds = segs + [extra[base["VERSION"]], extra[base["UUID"]], base["ID"], thread]
    cmds.insert(0 if spaced else len(cmds), chain)
    block = b"".join(cmds)
    header = struct.pack("<8I", *base["CPU"], 7, len(cmds), len(block), 1, 0)
    check(len(header)+len(block) <= min(1024, entry), "loader envelope too large")
    print(f"PASS: linked guest chain entry={entry:#x} slot offsets={first},{second} "
          f"stride={(second-first)//4} target section={marker:#x}")
    return (header+block).ljust(entry, b"\0") + seed[entry:]


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: fixture.py PRIVATE_BUILD_DIRECTORY")
    tmp = Path(sys.argv[1])
    try:
        for name, out in (("compact", "mp-chain"), ("spaced", "mp-chain-spaced")):
            (tmp/out).write_bytes(build((tmp/name).read_bytes(), name == "spaced"))
    except (OSError, ValueError, struct.error) as exc:
        sys.exit(f"self-rebase-chain: {exc}")
