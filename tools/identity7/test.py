"""Original, inert loader metadata and split-cache bytes only."""
import contextlib
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
from struct import pack, pack_into
import sys
import tempfile
import unittest
from unittest.mock import patch


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


HERE = Path(__file__).resolve().parent
check = module("identity7", HERE / "check.py")
fixture = module("synthetic", HERE.parent / "test_cache_inventory.py")
HELPER = sys.argv.pop()
PAGE = fixture.PAGE
CPU = 0x100000C
SUBTYPE = 0x80000002
# Fixed v1 evidence from the original inert fixtures, before the snapshot API.
FAT_PIN = "91472e6da7a460f8b9275facf815591e6642ab8ed4f81a10c6420b1773488865"
THIN_PIN = "b8b984e8226bbd750e3994f48cafe8c480f304a9cbbf8d88d0c907dfc2712c5f"


def thin():
    # Empty code section and slot contents: only the *metadata* are claimed.
    data = bytearray(8 * PAGE)
    cmds = []
    names = (b"__TEXT", b"__DATA_CONST", b"__AUTH_CONST", b"__DATA",
             b"__DATA_DIRTY", b"__TPRO_CONST", b"__LINKEDIT")
    for i, name in enumerate(names):
        offset = (i + int(i > 2)) * PAGE
        size = PAGE * (2 if i == 2 else 1)
        access = 5 if i == 0 else 1 if i == 6 else 3
        flags = 16 if i == 1 else 4 if i == 5 else 0
        pos = offset if i else 0x1000
        section = b"" if i == 6 else pack("<16s16sQQ8I", b"__data" if i else b"__text",
            name, pos, size if i else 4, pos, 2, 0, 0, 0 if i else 0x80000400, 0, 0, 0)
        cmds.append(pack("<II16s4Q4I", 0x19, 72 + len(section), name, offset, size, offset,
                         size, access, access, int(bool(section)), flags) + section)
    table = 7 * PAGE
    cmds.extend([pack("<6I", 0x32, 24, 1, 0xC0000, 0xC0000, 0),
                 pack("<II16s", 0x1B, 24, fixture.LOADER.bytes),
                 pack("<III20s", 15, 32, 12, b"/usr/lib/dyld"),
                 pack("<IIII256xQ8x", 5, 288, 6, 68, 0x1000),
                 pack("<IIII", 0x80000034, 16, table, 176)])
    commands = b"".join(cmds)
    pack_into("<8I", data, 0, 0xFEEDFACF, CPU, SUBTYPE, 7, len(cmds), len(commands), 0x85, 0)
    data[32:32+len(commands)] = commands
    pack_into("<7I", data, table, 0, 32, 168, 168, 0, 1, 0)
    pack_into("<8I", data, table + 32, 7, 0, 32, 56, 88, 112, 0, 0)
    for i, loc in ((1, 64), (2, 88), (4, 120), (5, 144)):
        pack_into("<IHHQIHH", data, table + loc, 26 if i == 2 else 24,
                  PAGE, 12, PAGE * i, 0, 2 if i == 2 else 1, 0)
    return data


def fat():
    # Both endpoints of the selected slice are inside, not at, a hash block boundary.
    offset = check.CHUNK - PAGE
    body = thin()
    header = pack(">7I", 0xCAFEBABE, 1, CPU, SUBTYPE, offset, len(body), 14)
    return bytearray(header.ljust(offset, b"\0") + body + b"container padding")


class Identity(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.files = [Path(folder.name) / f"private-name-{i}" for i in range(4)]
        self.files[0].write_bytes(fat())
        for i, f in enumerate(self.files[1:]):
            f.write_bytes(fixture.member(i))
        self.args = ["--build", "fixture", "--loader", str(self.files[0]),
                     "--main", str(self.files[1]), "--member", str(self.files[2]),
                     "--member", str(self.files[3])]

    def invoke(self, expected=0, fingerprint=None):
        mode = ["--expect", fingerprint] if fingerprint is not None else ["--observe"]
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                rc = check.main(HELPER, mode + self.args)
            except SystemExit as exc:
                rc = exc.code
        self.assertEqual(rc, expected, err.getvalue())
        self.assertNotIn("profile helper failed", err.getvalue())
        self.assertNotIn("private", out.getvalue() + err.getvalue())
        if expected:
            self.assertFalse(out.getvalue())
            self.assertTrue(err.getvalue())
            return err.getvalue()
        self.assertFalse(err.getvalue())
        result = json.loads(out.getvalue())
        self.assertEqual(result["status"], "not-admitted")
        self.assertEqual(result["comparison"], "match" if fingerprint else "none")
        return result

    def test_exact_file_and_slice(self):
        for body in (fat(), thin()):
            self.files[0].write_bytes(body)
            result = self.invoke()
            evidence = result["evidence"]
            image = evidence["loader"]
            self.assertEqual(image["entry_offset"], 4096)
            self.assertEqual(image["slice_sha256"], hashlib.sha256(thin()).hexdigest())
            self.assertEqual(image["file_sha256"], hashlib.sha256(body).hexdigest())
            self.assertEqual(image["uuid"], str(fixture.LOADER))
            for i, member in enumerate(evidence["cache"]["members"]):
                self.assertEqual(member["file_sha256"], hashlib.sha256(fixture.member(i)).hexdigest())
            canonical = json.dumps(evidence, sort_keys=True, separators=(",", ":")).encode("ascii")
            digest = hashlib.sha256(canonical).hexdigest()
            self.assertEqual(result["evidence_sha256"], digest)
            self.assertEqual(self.invoke(0, digest)["evidence"], evidence)
            self.assertEqual(self.files[0].read_bytes(), body)

    def snapshot(self, expected=FAT_PIN, build="fixture", members=None):
        return check.checked_snapshot(HELPER, expected=expected, build=build,
                                      loader=self.files[0], main=self.files[1],
                                      members=self.files[2:] if members is None else members)

    def test_immutable_wrapper_matches_legacy_pins(self):
        for original, pin in ((fat(), FAT_PIN), (thin(), THIN_PIN)):
            self.files[0].write_bytes(original)
            with patch.object(check, "_observe", wraps=check._observe) as observation:
                report = self.invoke(fingerprint=pin)
                self.assertIsNone(observation.call_args.args[2])  # CLI never captures
            with patch.object(os, "open", wraps=os.open) as opened:
                value = self.snapshot(pin)
                self.assertEqual([call.args[0] for call in opened.call_args_list
                                  if call.args[0] in self.files], self.files)
            self.assertEqual((value.cache_base, value.cache_size, value.cache_max_slide),
                             (fixture.BASE, 16 * PAGE, PAGE))
            self.assertIs(type(value.wrapper), bytes)
            self.assertIs(type(value.evidence_json), bytes)
            self.assertEqual(value.evidence_sha256, bytes.fromhex(pin))
            self.assertEqual(hashlib.sha256(value.evidence_json).digest(), value.evidence_sha256)
            self.assertEqual(json.loads(value.evidence_json), report["evidence"])
            self.assertNotIn("wrapper", repr(value))
            self.assertNotIn("container padding", repr(value))
            with self.assertRaises(TypeError):
                value.wrapper[0] = 0
            with self.assertRaises(AttributeError):
                value.wrapper = b"changed"
            self.files[0].unlink()
            self.files[0].write_bytes(b"replaced")
            self.assertEqual(value.wrapper, original)

    def test_snapshot_pin_required_and_all_files_bound(self):
        with patch.object(os, "lstat", side_effect=AssertionError("must reject before I/O")):
            for pin in (None, FAT_PIN.upper(), bytes.fromhex(FAT_PIN), "", FAT_PIN + "\n"):
                with self.assertRaises(check.pf.Invalid):
                    self.snapshot(pin)
            for invalid in ("private", [self.files[2]] * check.cache.MAX_FILES):
                with self.assertRaises(check.pf.Invalid):
                    self.snapshot(members=invalid)
        for change in (dict(expected="0" * 64), dict(build="25G342"),
                       dict(members=self.files[2:3]), dict(members=self.files[3:1:-1])):
            with self.assertRaises(check.pf.Invalid):
                self.snapshot(**change)
        for index, offset in ((0, -1), (0, check.CHUNK - PAGE + 4096),
                              (1, -1), (2, -1), (3, -1)):
            original = self.files[index].read_bytes()
            changed = bytearray(original)
            changed[offset] ^= 1
            self.files[index].write_bytes(changed)
            with self.assertRaisesRegex(check.pf.Invalid, "fingerprint mismatch"):
                self.snapshot()
            self.files[index].write_bytes(original)

    def test_snapshot_rechecks_retained_object_and_input_set(self):
        class Corrupt(io.BytesIO):
            def getvalue(self):
                data = bytearray(super().getvalue())
                data[check.CHUNK - PAGE + 4096] ^= 1
                return bytes(data)

        with patch.object(check, "BytesIO", Corrupt):
            with self.assertRaisesRegex(check.pf.Invalid, "retained wrapper mismatch"):
                self.snapshot()

        original = check.hashes
        def change(reader, *args, **kwargs):
            result = original(reader, *args, **kwargs)
            if reader.size == 3 * PAGE:
                self.files[0].write_bytes(thin())
            return result
        with patch.object(check, "hashes", change):
            with self.assertRaisesRegex(check.pf.Invalid, "input set changed"):
                self.snapshot()

    def test_replaced_descriptor_after_profile_cannot_supply_the_entry(self):
        replacement = self.files[0].with_name("replacement")
        changed = fat()
        changed[check.CHUNK - PAGE + 4096] ^= 1
        replacement.write_bytes(changed)
        real = check.subprocess.run

        def swap(*args, **kwargs):
            result = real(*args, **kwargs)
            self.assertEqual(result.returncode, 0)
            with replacement.open("rb") as other:
                os.dup2(other.fileno(), kwargs["stdin"])
            return result

        with patch.object(check.subprocess, "run", swap):
            with self.assertRaises(check.pf.Invalid):
                self.snapshot()

    def test_snapshot_detects_changed_hashed_range(self):
        real = os.pread
        main_id = os.stat(self.files[1])
        def swapped(fd, size, at):
            data = real(fd, size, at)
            if at == 0 and size == PAGE and os.path.samestat(main_id, os.fstat(fd)):
                data = data[:224] + pack("<Q", fixture.BASE + PAGE) + data[232:]
            return data

        with patch.object(os, "pread", swapped):
            with self.assertRaisesRegex(check.pf.Invalid, "main cache region changed"):
                self.snapshot()

    def test_content_not_just_uuid(self):
        digest = self.invoke()["evidence_sha256"]
        for i, at in ((0, -1), (0, check.CHUNK - PAGE + 4096), (1, -1), (2, -1), (3, -1)):
            data = bytearray(self.files[i].read_bytes())
            data[at] ^= 1
            self.files[i].write_bytes(data)
            self.assertIn("fingerprint mismatch", self.invoke(1, digest))
            data[at] ^= 1
            self.files[i].write_bytes(data)
        self.args[1] = "25G342"
        self.assertIn("fingerprint mismatch", self.invoke(1, digest))
        self.invoke(2, "private-invalid")

    def test_wrong_source_or_cache(self):
        for offset, blob in ((0x828, fixture.MAIN.bytes), (0x808, bytes(4))):
            data = fixture.member(1)
            data[offset:offset + len(blob)] = blob
            self.files[2].write_bytes(data)
            self.invoke(1)
        self.files[2].write_bytes(fixture.member(1))
        malformed = fat()
        malformed[12] = 0
        self.files[0].write_bytes(malformed)
        self.invoke(1)
        self.files[0].write_bytes(thin())
        self.args[-1], self.args[-3] = self.args[-3], self.args[-1]
        self.invoke(1)
        self.args = self.args[:-2]
        self.invoke(1)

    def test_inputs_must_be_stable_and_bounded(self):
        real_read = os.pread
        def short(fd, n, at):
            if n > 32:
                return b""
            return real_read(fd, n, at)
        with patch.object(os, "pread", short):
            self.assertIn("short content", self.invoke(1))
        real_hashes = check.hashes
        def change(*args, **kwargs):
            report = real_hashes(*args, **kwargs)
            if args[0].size == 3 * PAGE:
                self.files[0].write_bytes(thin())
            return report
        with patch.object(check, "hashes", change):
            self.assertIn("set changed", self.invoke(1))
        with patch.object(check, "MAX_SET", 16):
            self.assertIn("size limit", self.invoke(1))
        self.files[3].unlink()
        self.files[3].symlink_to(self.files[1])
        self.invoke(1)
        self.args[-1] = self.args[-3]
        self.assertIn("repeated", self.invoke(1))


if __name__ == "__main__":
    unittest.main()
