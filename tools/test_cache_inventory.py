"""Original inert metadata only. No SDK, installed OS, or system cache."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from uuid import UUID

TOOL = Path(__file__).resolve().with_name("macpad_cache_inventory.py")
spec = importlib.util.spec_from_file_location("cache", TOOL)
cache = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cache)

BASE = 0x180000000
PAGE = 0x4000
MAIN, CHILD, OTHER, LOADER = (UUID(int=x) for x in (1, 2, 3, 4))
MH = BASE + 5 * PAGE + 0x800
ENTRY = MH + 0x400


def put(buf, at, fmt, *args):
    struct.pack_into("<" + fmt, buf, at, *args)


def member(index, header=552, *, children=2):
    """Model Apple builder's child-specific bases, zero child size and parallel tables."""
    begin = BASE + 5 * index * PAGE
    uid = [MAIN, CHILD, OTHER][index]
    maps = [5, 3, 1] if index == 2 else [5]
    buf = bytearray(PAGE * len(maps))
    put(buf, 0, "16sII", b"dyld_v1  arm64e", header, len(maps))
    put(buf, 88, "16sQ", uid.bytes, 2)
    put(buf, 216, "IIQQQ", 1, 4096, begin, 0 if index else 16 * PAGE, 0 if index else PAGE)
    slides = header + len(maps) * 56
    put(buf, 312, "II", slides, len(maps))
    if header > 456:
        put(buf, 456, "I", int(index != 0))  # universal children can have distinct subtypes
    for i, prot in enumerate(maps):
        addr = begin + i * PAGE
        put(buf, header + i * 32, "QQQII", addr, PAGE, i * PAGE, prot, prot)
        extra = (2 * PAGE + 0x40, 48, 1) if i == 1 else (0, 0, 0)
        put(buf, slides + i * 56, "QQQQQQII", addr, PAGE, i * PAGE, *extra, prot, prot)
    if index == 0:
        if children:
            put(buf, 120, "QQ", MH, ENTRY)
        put(buf, 392, "II", 0x500, children)
        for i, child in enumerate([CHILD, OTHER][:children]):
            at = 0x500 + i * (56 if header > 456 else 24)
            put(buf, at, "16sQ", child.bytes, 5 * (i + 1) * PAGE)
            if header > 456:
                put(buf, at + 24, "32s", b".private-do-not-open")
    elif index == 1:
        # Inert anonymous data, no executable payload.
        put(buf, 0x800, "8I", 0xFEEDFACF, cache.pf.ARM64, 0x80000002, 7, 2, 312, 0, 0)
        put(buf, 0x820, "II16s", 0x1B, 24, LOADER.bytes)
        put(buf, 0x838, "IIII256xQ8x", 5, 288, 6, 68, ENTRY)
    else:
        put(buf, 2 * PAGE + 0x40, "III", 5, PAGE, 1)
    return buf


class Inventory(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.paths = [Path(folder.name) / f"private-image-{i}" for i in range(3)]
        for i, path in enumerate(self.paths):
            path.write_bytes(member(i))
        self.base = ["--build", "fixture", "--main", str(self.paths[0])]
        self.children = ["--member", str(self.paths[1]), "--member", str(self.paths[2])]
        self.full = self.base + self.children

    def invoke(self, args, code=0):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                actual = cache.main(args)
            except SystemExit as exc:
                actual = exc.code
        self.assertEqual(actual, code, err.getvalue())
        self.assertNotIn("private", out.getvalue() + err.getvalue())
        if code:
            self.assertEqual(out.getvalue(), "")
            self.assertTrue(err.getvalue())
            return err.getvalue()
        self.assertEqual(err.getvalue(), "")
        return json.loads(out.getvalue())

    def test_documented_command(self):
        args = self.full + ["--main-uuid", str(MAIN), "--loader-uuid", str(LOADER)]
        r = subprocess.run([sys.executable, "-I", "-B", str(TOOL)] + args,
                           capture_output=True, text=True, check=True)
        self.assertEqual(r.stderr, "")
        self.assertNotIn("private", r.stdout)
        obj = json.loads(r.stdout)
        self.assertEqual(obj["status"], "not-admitted")
        self.assertEqual(obj["arch"], "arm64e")
        self.assertEqual(obj["members"][-1]["slide_versions"], [5])
        self.assertTrue(obj["members"][-1]["auth_data"])
        self.assertEqual(obj["dyld"], {"member": 1, "header_file_offset": "0x800",
                                      "entry_file_offset": "0xc00", "thread_pc_checked": True,
                                      "uuid": str(LOADER), "raw_subtype": "0x80000002"})

    def test_no_discovery_or_payload_reads(self):
        original = cache.pf.os.pread
        def check(fd, n, at):
            self.assertLessEqual(n, 32)
            self.assertTrue(at + n <= 0x500 or any(
                0x500 + d <= at and at + n <= 0x518 + d for d in (0, 56)) or
                (0x800 <= at and at + n <= 0x800 + 344) or
                (at == 2 * PAGE + 0x40 and n == 4))
            return original(fd, n, at)
        with patch.object(cache.pf.os, "pread", check):
            self.invoke(self.full)
            self.paths[1].unlink()
            obj = self.invoke(self.base + ["--list-only"])
            self.assertEqual(len(obj["members"]), 1)
            self.assertEqual(len(obj["declared_children"]), 2)
            self.assertIsNone(obj["dyld"])
            self.invoke(self.full, 1)

    def write_v5(self, pages=17):
        """One sparse member with an auth mapping and packed, original v5 metadata."""
        main = member(0)
        link = (pages + 1) * PAGE
        length = 24 + 2 * pages
        tail = 0x42  # No eight-byte alignment requirement on the table itself.
        link_size = (tail + length + PAGE - 1) // PAGE * PAGE
        put(main, 232, "Q", 10 * PAGE + link + link_size)
        self.paths[0].write_bytes(main)
        buf = member(2)
        for at in (552 + 32, 720 + 56):
            put(buf, at + 8, "Q", pages * PAGE)
        put(buf, 720 + 56 + 24, "QQ", link + tail, length)
        for at in (552 + 64, 720 + 112):
            put(buf, at, "QQQ", BASE + 10 * PAGE + link, link_size, link)
        with self.paths[2].open("wb") as f:
            f.write(buf[:PAGE])
            f.seek(link + tail)
            f.write(struct.pack("<III4xQ", 5, PAGE, pages, BASE))
            f.write(struct.pack("<H", 0))
            f.write(bytes([255, 255]) * (pages - 2))
            f.write(struct.pack("<H", PAGE - 8))
            f.truncate(link + link_size)
        return link + tail

    def test_v5_opt_in_and_reads(self):
        # Existing version-only observations, including identity7, don't change.
        self.assertNotIn("slide_v5", self.invoke(self.full))
        self.invoke(self.full + ["--check-v5"], 1)  # old inert table has padding
        self.invoke(self.base + ["--list-only", "--check-v5"], 2)
        at = self.write_v5()
        original = cache.pf.os.pread
        spans = []

        def check(fd, n, offset):
            if offset >= PAGE:
                self.assertLessEqual(n, 32)
                self.assertTrue(at <= offset and offset + n <= at + 58)
                spans.append((offset - at, n))
            return original(fd, n, offset)

        with patch.object(cache.pf.os, "pread", check):
            old = self.invoke(self.full)
            self.assertEqual(spans, [(0, 4)])
            spans.clear()
            result = self.invoke(self.full + ["--check-v5"])
            self.assertEqual(spans, [(0, 4), (4, 20), (24, 32), (56, 2)])
        self.assertEqual(result.pop("slide_v5"), {"profile": "arm64e-page-starts-v1",
                                                 "mappings": 1, "pages": 17, "pages_with_starts": 2})
        self.assertEqual(old, result)
        self.assertEqual(result["status"], "not-admitted")

    def test_v5_rejections(self):
        at = self.write_v5()
        for off, fmt, value in (
            (at, "I", 3), (at + 4, "I", 4096), (at + 8, "I", 18),
            (at + 16, "Q", BASE + 10 * PAGE), (at + 24, "H", 4),
            (at + 56, "H", PAGE), (at + 56, "H", 0xfffe),
            (720 + 56 + 32, "Q", 4), (720 + 56 + 32, "Q", 57),
            (720 + 56 + 24, "QQ", (0, 0)),
        ):
            with self.subTest(off=off, value=value):
                self.write_v5()
                with self.paths[2].open("r+b") as f:
                    f.seek(off)
                    f.write(struct.pack("<" + fmt, *(value if isinstance(value, tuple) else (value,))))
                self.invoke(self.full)
                self.invoke(self.full + ["--check-v5"], 1)
        self.paths[0].write_bytes(member(0, children=0))
        self.assertIn("no v5", self.invoke(self.base + ["--check-v5"], 1))

    def test_v5_budget(self):
        self.write_v5(32768)
        self.invoke(self.full)
        self.assertIn("budget", self.invoke(self.full + ["--check-v5"], 1))

    def test_old_stride_and_no_children(self):
        for i, path in enumerate(self.paths):
            path.write_bytes(member(i, header=456))
        obj = self.invoke(self.full)
        self.assertEqual(obj["declared_children"][-1]["uuid"], str(OTHER))
        self.assertIsNone(obj["members"][0]["cache_subtype"])
        self.paths[0].write_bytes(member(0, children=0))
        self.assertIsNone(self.invoke(self.base)["dyld"])
        self.invoke(self.base + ["--loader-uuid", str(LOADER)], 1)

    def test_missing_swapped_duplicate_or_wrong_identity(self):
        for args in (self.base, self.full[:-2], self.full + self.children,
                     self.base + self.children[2:] + self.children[:2],
                     self.base + self.children[:2] * 2, self.full + ["--main-uuid", str(LOADER)],
                     self.full + ["--loader-uuid", str(MAIN)]):
            self.invoke(args, 1)
        self.paths[2].unlink()
        self.paths[2].symlink_to(self.paths[0])
        self.invoke(self.full, 1)

    def test_rejected_metadata(self):
        for index, at, fmt, value in (
            (0, 16, "I", 392), (0, 20, "I", 0), (0, 216, "I", 2), (1, 220, "I", 512),
            (0, 232, "Q", (1 << 64) - 1), (0, 312, "I", 560), (0, 316, "I", 2),
            (0, 392, "I", 0x3ff0), (0, 396, "I", 128), (1, 396, "I", 1),
            (0, 0x500, "16s", MAIN.bytes), (0, 0x538, "16s", CHILD.bytes),
            (0, 0x510, "Q", 1), (0, 0x548, "Q", 5 * PAGE), (1, 224, "Q", BASE),
            (1, 88, "16s", bytes(16)), (1, 104, "Q", 1), (1, 0, "16s", b"dyld_v1   arm64"),
            (0, 120, "Q", BASE + PAGE), (0, 128, "Q", MH + 32), (0, 128, "Q", ENTRY + 4),
            (0, 128, "Q", ENTRY + 1), (0, 128, "Q", BASE + PAGE * 6),
            (1, 0x800, "I", 0), (1, 0x80c, "I", 2), (1, 0x828, "16s", bytes(16)),
            (2, 552 + 32, "Q", BASE + 10 * PAGE), (2, 552 + 16, "Q", 16),
            (2, 552 + 24, "I", 7), (2, 720 + 56 + 24, "Q", 1),
            (2, 720 + 56 + 32, "Q", 3), (2, 720 + 56 + 32, "Q", PAGE),
            (2, 720 + 56 + 48, "I", 5), (2, 2 * PAGE + 0x40, "I", 0),
        ):
            with self.subTest(index=index, at=at, value=value):
                buf = member(index)
                put(buf, at, fmt, value)
                self.paths[index].write_bytes(buf)
                self.invoke(self.full, 1)
                self.paths[index].write_bytes(member(index))

    def test_cross_file_overlap_and_sparse_file(self):
        buf = member(1)
        # Metadata can be inspected in a large file without reading image contents.
        with self.paths[1].open("r+b") as f:
            f.truncate(1 << 30)
        self.invoke(self.full)
        for at in (552, 608):
            put(buf, at + 8, "Q", 6 * PAGE)
        self.paths[1].write_bytes(buf.ljust(6 * PAGE, b"\0"))
        self.assertIn("overlap", self.invoke(self.full, 1))

    def test_bad_arguments(self):
        for extra in (["--main-uuid", "private"], ["--loader-uuid", str(UUID(int=0))],
                      ["--list-only"], ["--build", "private"], ["--unknown"]):
            self.invoke(self.full + extra, 2)


if __name__ == "__main__":
    unittest.main()
