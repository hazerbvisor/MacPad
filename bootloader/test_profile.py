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
