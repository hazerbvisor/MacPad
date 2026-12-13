"""Self-authored metadata and optional build outputs only."""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("pf", Path(__file__).with_name("macpad_preflight.py"))
pf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pf)
FIXTURES = sys.argv[1:]
IDENT = bytes(range(16))
LABEL = "00010203-0405-0607-0809-0a0b0c0d0e0f"
UUID = struct.pack("<II16s", 0x1B, 24, IDENT)
MAIN = struct.pack("<IIQQ", 0x80000028, 24, 992, 0)
THREAD = struct.pack("<IIII256xQ8x", 5, 288, 6, 68, 0x123456784000)


def thin(*commands, raw=0, kind=2, flags=0):
    body = b"".join(commands)
    header = struct.pack("<8I", 0xFEEDFACF, pf.ARM64, raw, kind, len(commands), len(body), flags, 0)
    return (header + body).ljust(1024, b"\0")


def segment(name, sections=()):
    body = b"".join(struct.pack("<16s16s48x", s, name) for s in sections)
    return struct.pack("<II16s40xII", 0x19, 72+len(body), name, len(sections), 0) + body


def loader(*extra, raw=0, sections=(b"__text",)):
    # Deliberately no code or valid address ranges: a metadata inventory
    # cannot establish that a file is executable.
    version = struct.pack("<6I", 0x32, 24, 1, 0xC0000, 0xC0000, 0)
    name = struct.pack("<III20s", 0xF, 32, 12, b"/usr/lib/dyld")
    return thin(segment(b"__TEXT", sections), segment(b"__LINKEDIT"), version, name, THREAD,
                *extra, raw=raw, kind=7, flags=1)


def fat(magic):
    fmt = pf.FAT[magic]
    suffix = (0,) if struct.calcsize(fmt) == 32 else ()
    header = magic + struct.pack(fmt[0] + "I", 2)
    first = struct.pack(fmt, pf.ARM64, 0, 1024, 1024, 10, *suffix)
    second = struct.pack(fmt, pf.ARM64, 2, 2048, 1024, 10, *suffix)
    return (header + first + second).ljust(1024, b"\0") + thin(MAIN) + thin(THREAD, raw=0x80000002, kind=7)


def read_bytes(data, inspect=pf.image_info):
    def fetch(fd, count, offset):
        return bytes(data[offset:offset+count])
    with patch.object(os, "pread", side_effect=fetch):
        return inspect(pf.Reader(-1, len(data)))


def invoke(*argv):
    stdout, stderr = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
        try:
            rc = pf.main(list(argv))
        except SystemExit as error:
            rc = error.code
    return rc, stdout.getvalue(), stderr.getvalue()


class Preflight(unittest.TestCase):
    def test_subtype_and_entry(self):
        sample = thin(UUID, THREAD, kind=7, raw=0x80000002)
        self.assertEqual(read_bytes(sample), [{
            "uuid": LABEL, "raw_subtype": "0x80000002", "filetype": 7,
            "runtime_subtype": "unsupported-arm64e",
            "entry": {"command": "LC_UNIXTHREAD", "flavor": 6, "count": 68,
                      "pc": "0x123456784000"}}])
        self.assertEqual(read_bytes(thin(MAIN))[0]["entry"]["entryoff"], "0x3e0")
        self.assertIsNone(read_bytes(thin(UUID, kind=6))[0]["entry"])
        self.assertEqual(read_bytes(thin(UUID, raw=1))[0]["runtime_subtype"], "unsupported-subtype")

    def test_fat(self):
        for magic in pf.FAT:
            slices = read_bytes(fat(magic))
            self.assertEqual([s["raw_subtype"] for s in slices], ["0x00000000", "0x80000002"])
        test = bytearray(fat(b"\xca\xfe\xba\xbe"))
        for offset, value in ((4, 33), (24, 32), (36, 1024), (40, 1025), (32, 0)):
            edited = test.copy()
            struct.pack_into(">I", edited, offset, value)
            with self.assertRaises(pf.Invalid):
                read_bytes(edited)
        struct.pack_into(">I", test, 8, 0x01000007)  # Ignore non-ARM slices.
        self.assertEqual(len(read_bytes(test)), 1)

    def test_loader_role(self):
        plain = read_bytes(loader(), pf.loader_info)
        self.assertEqual(plain["status"], "not-admitted")
        self.assertEqual(plain["slices"][0]["blockers"], [])
        chains = struct.pack("<IIII", 0x80000034, 16, 0xF0000000, 0x10000)
        unknown = struct.pack("<II", 0xDEADBEEF, 8)
        data = loader(UUID, segment(b"__DATA"), chains, unknown, raw=0x80000002,
                      sections=(b"__text", b"__const"))
        self.assertNotIn("blockers", read_bytes(data)[0])
        report = read_bytes(data, pf.loader_info)
        self.assertEqual(report["status"], "not-admitted")
        self.assertEqual(report["slices"][0]["uuid"], LABEL)
        self.assertEqual(report["slices"][0]["blockers"], [
            "extra-sections", "extra-segments", "loader-chained-fixups-unsupported",
            "loader-lc-uuid-unsupported", "unsupported-arm64e", "unsupported-load-command"])
        for magic in pf.FAT:
            fat_report = read_bytes(fat(magic), pf.loader_info)
            self.assertEqual(fat_report["status"], "not-admitted")
            first, second = fat_report["slices"]
            self.assertIn("not-mh-dylinker", first["blockers"])
            self.assertIn("requires-thin-image", first["blockers"])
            self.assertIn("requires-thin-image", second["blockers"])
            self.assertIn("unsupported-arm64e", second["blockers"])

    def test_loader_negative_inventory(self):
        for data, reason in (
            (loader(raw=1), "unsupported-subtype"),
            (loader(sections=()), "unsupported-text-layout"),
            (loader(sections=(b"__const",)), "unsupported-text-layout"),
            (loader(segment(b"__TEXT")), "duplicate-text"),
            (loader(segment(b"__LINKEDIT", (b"__x",))), "extra-sections"),
            (thin(UUID, kind=7), "missing-unixthread"),
            (thin(THREAD, kind=7), "unsupported-header-flags"),
            (thin(struct.pack("<IIII256xQ8x", 5, 288, 6, 68, 3), kind=7), "invalid-thread-pc"),
            (thin(struct.pack("<6I", 0x32, 24, 2, 1, 0, 0), kind=7), "unsupported-platform-or-version"),
        ):
            self.assertIn(reason, read_bytes(data, pf.loader_info)["slices"][0]["blockers"])
        for bad in (struct.pack("<II", 0x19, 8), struct.pack("<II", 0x32, 8),
                    struct.pack("<II", 0x80000034, 8), struct.pack("<II56xII", 0x19, 72, 2, 0),
                    struct.pack("<6I", 0x32, 24, 1, 2, 3, 1)):
            with self.assertRaises(pf.Invalid):
                read_bytes(loader(bad), pf.loader_info)
        # Valid command extents but too many metadata reads for one file.
        with self.assertRaisesRegex(pf.Invalid, "budget"):
            read_bytes(thin(*([segment(b"__DATA")] * 2400), kind=7), pf.loader_info)

    def test_loader_cli(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "private-name"
            data = loader(segment(b"PRIVATE_LABEL"), UUID)
            path.write_bytes(data)
            before = path.stat()
            code, out, err = invoke("--build", "fixture", "--loader", str(path))
            self.assertEqual((code, err), (0, ""))
            self.assertEqual(json.loads(out), {"images": [], "build": "fixture",
                                              "loader": read_bytes(data, pf.loader_info)})
            self.assertNotIn("PRIVATE_LABEL", out)
            self.assertNotIn(str(path), out)
            self.assertEqual(path.stat().st_mtime_ns, before.st_mtime_ns)
            self.assertEqual(path.read_bytes(), data)
            self.assertEqual(invoke("--build", "fixture", "--loader", str(path),
                                    "--loader", str(path))[:2], (2, ""))
            self.assertEqual(invoke("--build", "fixture")[:2], (2, ""))
            self.assertEqual(invoke("--build", "fixture", "--image", str(path),
                                    "--loader", str(path)+"-missing"),
                             (1, "", "preflight: loader: cannot inspect input\n"))

    def test_invalid(self):
        sample = thin(UUID, THREAD, kind=7)
        for n in range(32 + len(UUID) + len(THREAD)):
            with self.assertRaises(pf.Invalid):
                read_bytes(sample[:n])
        for malformed in (
            thin(), thin(MAIN, MAIN), thin(MAIN, THREAD), thin(UUID, UUID), thin(MAIN)[:995],
            thin(struct.pack("<II", 0x19, 0)), thin(struct.pack("<II", 5, 8)),
            thin(struct.pack("<IIII", 5, 16, 6, 68)), thin(struct.pack("<II", 0x19, 0xFFFFFFF8)),
            thin(struct.pack("<IIQQ", 0x80000028, 24, 0, 0)), thin(*([UUID] * 4097)),
        ):
            with self.assertRaises(pf.Invalid):
                read_bytes(malformed)

    def test_read_budget(self):
        # Ignore unrelated payloads, even in a multi-gigabyte file. Only
        # the PC field, not the general-purpose registers, may be requested.
        sample = thin(UUID, THREAD, kind=7)
        requested = []
        def read(fd, n, off):
            requested.append((off, n))
            return sample[off:off+n]
        with patch.object(os, "pread", side_effect=read):
            reader = pf.Reader(-1, 1 << 34)
            pf.image_info(reader)
            self.assertEqual(requested, [(0, 4), (0, 32), (32, 8), (40, 16),
                                         (56, 8), (64, 8), (328, 8)])
            reader.remaining = 3
            with self.assertRaises(pf.Invalid):
                pf.image_info(reader)
            with self.assertRaises(pf.Invalid):
                pf.Reader(-1, 1 << 35).get(0, 33)

    def test_cache(self):
        cache = bytearray(136)
        struct.pack_into("<16sII64x16s", cache, 0, b"dyld_v1  arm64e", 104, 1, IDENT)
        self.assertEqual(read_bytes(cache, pf.cache_uuid), LABEL)
        with self.assertRaises(pf.Invalid):
            read_bytes(cache[:-1], pf.cache_uuid)
        cache[88:104] = bytes(16)
        with self.assertRaises(pf.Invalid):
            read_bytes(cache, pf.cache_uuid)

    def test_private_read_only(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            path = root / "private-name"
            data = thin(UUID, THREAD, kind=7, raw=0x80000002) + b"none-of-this-payload"
            path.write_bytes(data)
            before = path.stat()
            rc, out, err = invoke("--build", "25G83", "--image", str(path))
            self.assertEqual((rc, err), (0, ""))
            self.assertEqual(json.loads(out), {"build": "25G83", "images": [read_bytes(data)]})
            self.assertEqual(path.stat().st_mtime_ns, before.st_mtime_ns)
            self.assertEqual(path.read_bytes(), data)
            link = root / "link"
            link.symlink_to(path)
            pipe = root / "pipe"
            os.mkfifo(pipe)
            for bad in (link, root, pipe, root / "missing"):
                rc, out, err = invoke("--build", "fixture", "--image", str(path), "--image", str(bad))
                self.assertEqual((rc, out), (1, ""))
                self.assertNotIn(str(root), err)
            for args in (["--image", str(path)], ["--build", "private-name", "--image", str(path)],
                         ["--build", "fixture"] + ["--image", str(path)] * 9):
                rc, out, err = invoke(*args)
                self.assertEqual((rc, out), (2, ""))
                self.assertNotIn("private-name", err)

    def test_local_fixtures(self):
        if not FIXTURES:
            return
        app, lib, loader = FIXTURES
        code, out, err = invoke("--build", "fixture", "--image", app, "--image", lib, "--image", loader)
        self.assertEqual((code, err), (0, ""))
        images = [s[0] for s in json.loads(out)["images"]]
        self.assertEqual([im["filetype"] for im in images], [2, 6, 7])
        code, out, err = invoke("--build", "fixture", "--loader", loader, "--image", app)
        self.assertEqual((code, err), (0, ""))
        self.assertEqual(json.loads(out)["loader"], {"status": "not-admitted",
                                                    "slices": [dict(images[2], blockers=[])]})
        self.assertEqual(images[0]["entry"]["command"], "LC_MAIN")
        self.assertIsNone(images[1]["entry"])
        self.assertEqual(images[2]["entry"], {"command": "LC_UNIXTHREAD", "flavor": 6,
                                             "count": 68, "pc": "0x400"})


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
