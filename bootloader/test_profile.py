"""Independent, inert Mach-O metadata. No SDK, system loader or instruction bytes."""
from pathlib import Path
from struct import pack, pack_into
from subprocess import run
import os
import sys

ARM = 0x0100000C
BASE = 0x102000000
CLI, TEST, TMP = sys.argv[1:]
path = Path(TMP) / "private-label"


def seg(name, index, section, protection, flags=0):
    off = index * 4096
    tail = b""
    if section:
        pos = off if index else 1024
        tail = pack("<16s16sQQ8I", section, name, BASE + pos, 64, pos, 2, 0, 0,
                    0 if index else 0x80000400, 0, 0, 0)
    return pack("<II16s4Q4I", 0x19, 72 + len(tail), name, BASE + off, 4096, off,
                4096, protection, protection, int(bool(tail)), flags) + tail


def image(subtype=0, fmt=6):
    cmds = [
        seg(b"__TEXT", 0, b"__text", 5), seg(b"__DATA_CONST", 1, b"__const", 3, 16),
        seg(b"__DATA", 2, b"__data", 3), seg(b"__LINKEDIT", 3, b"", 1),
        pack("<6I", 0x32, 24, 1, 0xC0000, 0xC0000, 0),
        pack("<II16s", 0x1B, 24, bytes(range(16))),
        pack("<III20s", 15, 32, 12, b"/usr/lib/dyld"),
        pack("<IIII256xQ8x", 5, 288, 6, 68, BASE + 1024),
        pack("<IIII", 0x80000034, 16, 12288, 72),
    ]
    b = bytearray(16384)
    block = b"".join(cmds)
    assert len(block) + 32 == 944
    pack_into("<8I", b, 0, 0xFEEDFACF, ARM, subtype, 7, len(cmds), len(block), 1, 0)
    b[32:944] = block
    pack_into("<7I", b, 12288, 0, 28, 72, 72, 0, 1, 0)
    pack_into("<5I", b, 12316, 4, 0, 20, 0, 0)
    pack_into("<IHHQIHH", b, 12336, 24, 4096, fmt, 4096, 0, 1, 0)
    return b


def invoke(item, ok=True):
    result = run([CLI, str(item)], capture_output=True, text=True, check=False)
    assert result.returncode == (0 if ok else 1), (result.returncode, result.stderr)
    assert "private-label" not in (result.stdout + result.stderr)
    if not ok:
        assert not result.stdout
    assert "status=not-admitted" in result.stdout + result.stderr
    return result.stdout


def check(data, ok=True):
    path.write_bytes(data)
    before = path.stat()
    out = invoke(path, ok)
    assert before.st_mtime_ns == path.stat().st_mtime_ns and data == path.read_bytes()
    return out


def fat(endian, width):
    def record(raw, offset):
        if width == 32:
            return pack(endian + "IIQQII", ARM, raw, offset, 16384, 12, 0)
        return pack(endian + "5I", ARM, raw, offset, 16384, 12)
    head = pack(endian + "II", 0xCAFEBABF if width == 32 else 0xCAFEBABE, 2)
    head += record(0, 4096) + record(2, 20480)
    return bytearray(head.ljust(4096, b"\0")) + image() + image(0x80000002, 12)


original = image()
assert "entry-offset=0x400" in check(original)
run([TEST, str(path)], check=True)
for endian in "<>":
    for width in (20, 32):
        universal = fat(endian, width)
        out = check(universal)
        assert "slices=2" in out and "raw-subtype=0x80000002" in out
        assert "chain-format=12" in out and "blockers=0x827 " in out
        pack_into(endian + ("Q" if width == 32 else "I"), universal, 16 + width, 4096)
        check(universal, False)
for off, fmt, value in [
    (4, "I", 0), (16, "I", 4000), (20, "I", 40), (36, "I", 0), (96, "I", 257),
    (56, "Q", 2**64 - 8), (72, "Q", 16380), (136, "Q", 12345),
    (184+24, "Q", BASE), (184+40, "Q", 0), (644, "I", 280),
    (652, "I", 67), (936, "I", 0), (940, "I", 4097), (12292, "I", 72),
    (12296, "I", 37), (12316, "I", 5), (12324, "I", 4), (12336, "I", 25),
    (12356, "H", 4096),
]:
    changed = original.copy()
    pack_into("<" + fmt, changed, off, value)
    check(changed, False)
for pc in (BASE + 4, BASE + 1025, BASE + 1088, BASE + 4096, 2**64 - 1):
    changed = original.copy()
    pack_into("<Q", changed, 912, pc)
    assert "entry-not-in-rx-text" in check(changed)
for end in (0, 7, 31, 32, 943, 4096, 12288, 16383):
    check(original[:end], False)
link = path.with_name("link")
link.symlink_to(path)
pipe = path.with_name("pipe")
os.mkfifo(pipe)
for bad in (link, pipe, path.parent, path.with_name("missing")):
    invoke(bad, False)
# One heavily populated command table, over the single cumulative budget.
arch = pack("<8I", 0xFEEDFACF, ARM, 0, 7, 4096, 4096*8, 1, 0) + pack("<II", 2, 8)*4096
head = pack(">II", 0xCAFEBABE, 2)
head += b"".join(pack(">5I", ARM, 0, 128+i*len(arch), len(arch), 0) for i in range(2))
check(head.ljust(128, b"\0") + arch*2, False)
print("PASS: dyld profile, universal tables, denied reads, range and chain rejection")


def userland24():
    # Independently constructed bytes; never include any system image data.
    pg = 16384
    b = bytearray(8 * pg)
    cmds = []
    names = [b"__TEXT", b"__DATA_CONST", b"__AUTH_CONST", b"__DATA", b"__DATA_DIRTY",
             b"__TPRO_CONST", b"__LINKEDIT"]
    for i, name in enumerate(names):
        idx = i + (i > 2)
        off = idx * pg
        size = 2 * pg if i == 2 else pg
        access = 5 if not i else 1 if i == 6 else 3
        flags = 16 if i == 1 else 4 if i == 5 else 0
        pos = off if i else 4096
        section = pack("<16s16sQQ8I", b"__data" if i else b"__text", name,
                       BASE + pos, size if i else 64, pos, 2, 0, 0,
                       0 if i else 0x80000400, 0, 0, 0) if i != 6 else b""
        cmds.append(pack("<II16s4Q4I", 0x19, 72 + len(section), name, BASE + off,
                         size, off, size, access, access, int(bool(section)), flags) + section)
    cmds.extend([pack("<6I", 0x32, 24, 1, 0xC0000, 0xC0000, 0),
                 pack("<II16s", 0x1B, 24, bytes(range(16))),
                 pack("<III20s", 15, 32, 12, b"/usr/lib/dyld"),
                 pack("<IIII256xQ8x", 5, 288, 6, 68, BASE + 4096),
                 pack("<IIII", 0x80000034, 16, 7*pg, 176)])
    block = b"".join(cmds)
    pack_into("<8I", b, 0, 0xFEEDFACF, ARM, 0x80000002, 7, len(cmds), len(block), 0x85, 0)
    b[32:32+len(block)] = block
    chain = 7 * pg
    pack_into("<7I", b, chain, 0, 32, 176, 176, 0, 1, 0)
    pack_into("<8I", b, chain+32, 7, 0, 32, 56, 88, 112, 0, 0)
    for page, loc in ((1, 64), (2, 88), (4, 120), (5, 144)):
        pack_into("<IHHQIHH", b, chain + loc, 32 if page == 2 else 24,
                  pg, 12, page * pg, 0, 2 if page == 2 else 1, 8)
    pack_into("<H", b, chain+88+24, 8)
    for page in range(1, 6):
        first = (1 << 51) | (0x44 << 43 if page == 1 else 0) | 4096
        second = (1 << 63) | (page << 32) | 0x1008
        pack_into("<2Q", b, page*pg + 8, first, second)
    return b


profile = userland24()
assert "userland24-issues=0x0 userland24-starts=5 entry7-profile=header-mismatch" in check(profile)
run([str(Path(TMP) / "test_arm64e"), str(path)], check=True)
for off, fmt, value in [
    (24, "I", 1), (28, "I", 1), (184+68, "I", 0), (184+60, "I", 7),
    (184+72+48, "I", 0), (184+72+64, "I", 1), (184+72+40, "Q", 12),
    (7*16384+16, "I", 1), (7*16384+40, "I", 0), (7*16384+70, "H", 2),
    (7*16384+72, "Q", 32768), (7*16384+86, "H", 0x8000),
    (7*16384+86, "H", 16384), (7*16384+86, "H", 1),
]:
    changed = profile.copy()
    pack_into("<" + fmt, changed, off, value)
    assert "userland24-starts=0" in check(changed), (off, fmt, value)
# Extra load command envelopes must be recognized and unique. Their
# dependent records are not consumed by this local chain census.
for ids, allowed in [([0x80000033, 2, 0xb, 0x2a, 0x1e, 0x26, 0x29, 0x1d], True),
                     ([0x26, 0x26], False), ([0x12345678], False)]:
    extra = b""
    for tag in ids:
        n = {2: 24, 0xb: 80}.get(tag, 16)
        extra += pack("<II", tag, n).ljust(n, b"\0")
    changed = profile.copy()
    count = int.from_bytes(changed[16:20], "little")
    span = int.from_bytes(changed[20:24], "little")
    changed[32 + span:32 + span + len(extra)] = extra
    pack_into("<II", changed, 16, count + len(ids), span + len(extra))
    assert ("userland24-starts=5" in check(changed)) == allowed
changed = profile.copy()
pack_into("<II", changed, 7*16384 + 8, 0, 120)
check(changed, False)  # No imported names may overlap the starts table.
for raw in (0x80000002, 2):
    header = pack(">7I", 0xCAFEBABE, 1, ARM, raw, 16384, len(profile), 14)
    fat_profile = header.ljust(16384, b"\0") + profile
    assert ("userland24-starts=5" in check(fat_profile)) == (raw == 0x80000002)

# Disjoint auxiliary tables in the 16 KiB LINKEDIT segment. The source
# version is opaque, and dynamic-symbol groups use indices, not file offsets.
link = 7 * 16384
extra = b"".join([
    pack("<4I", 0x80000033, 16, link+176, 16),
    pack("<20I", 0xb, 80, 0, 1, 1, 2, 3, 0, link+256, 1, link+264, 1,
         link+320, 1, link+324, 1, link+328, 1, link+336, 1),
    pack("<6I", 2, 24, link+192, 3, link+240, 16),
    pack("<IIQ", 0x2a, 16, 2**64-1),
    pack("<4I", 0x1e, 16, link+344, 8),
    pack("<4I", 0x26, 16, link+352, 8),
    pack("<4I", 0x29, 16, link+360, 8),
    pack("<4I", 0x1d, 16, link+368, 16384-368),
])
aux = profile.copy()
count = int.from_bytes(aux[16:20], "little")
span = int.from_bytes(aux[20:24], "little")
aux[32+span:32+span+len(extra)] = extra
pack_into("<II", aux, 16, count+8, span+len(extra))
assert "userland24-starts=5" in check(aux)
# Every declared file offset is relative to the selected slice.
prefix = pack(">7I", 0xCAFEBABE, 1, ARM, 0x80000002, 16384, len(aux), 14)
assert "userland24-starts=5" in check(prefix.ljust(16384, b"\0") + aux)
for field, value in [(8, link+175), (16+16, 2**32-1), (16+20, 3),
                     (96+8, link-1), (96+12, 2**28), (96+16, link+239),
                     (136+8, link+345), (152+8, link+344), (168+12, 7),
                     (184+12, 16384-367)] + [(16+36+8*i, 2**31) for i in range(6)]:
    changed = aux.copy()
    pack_into("<I", changed, 32+span+field, value)
    assert "userland24-issues=0x2c userland24-starts=0" in check(changed), field
# A malformed starts offset would be read if overlapping offsets were followed.
changed = aux.copy()
pack_into("<I", changed, 32+span+8, link)
pack_into("<I", changed, link+4, 1)
assert "userland24-issues=0x2c userland24-starts=0" in check(changed)
print("PASS: ARM64e auxiliary table spans, symbols, checked widths and relative offsets")
