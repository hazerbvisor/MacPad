#!/usr/bin/env python3
"""Print limited ARM64 Mach-O metadata from explicit local inputs, never run them."""
import argparse
import json
import os
import re
import stat
import struct
import sys
from uuid import UUID

ARM64 = 0x0100000C
FAT = {
    b"\xca\xfe\xba\xbe": ">IIIII", b"\xbe\xba\xfe\xca": "<IIIII",
    b"\xca\xfe\xba\xbf": ">IIQQII", b"\xbf\xba\xfe\xca": "<IIQQII",
}
MAX_READ = 65536  # Cumulative metadata bytes per file, including all slices.
MAX_COMMANDS = 4096
MAX_IMAGES = 8


class Invalid(Exception):
    """Only fixed, path-free diagnostics are printed."""


def require(valid, reason="invalid metadata"):
    if not valid:
        raise Invalid(reason)


class Reader:
    def __init__(self, fd, size):
        self.fd, self.size, self.remaining = fd, size, MAX_READ

    def get(self, offset, n):
        require(0 <= offset <= self.size and 0 < n <= self.size - offset, "truncated metadata")
        require(n <= 32 and n <= self.remaining, "metadata read budget exceeded")
        self.remaining -= n
        data = os.pread(self.fd, n, offset)
        require(len(data) == n, "short metadata read")
        return data


def inspect_path(path, inspect):
    # No search or fallback. Reject symlinks at the last component, pipes,
    # devices and directories. Check identity again after the read-only open.
    before = os.lstat(path)
    require(stat.S_ISREG(before.st_mode), "expected a regular file")
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_NOCTTY)
    try:
        opened = os.fstat(fd)
        require(stat.S_ISREG(opened.st_mode) and os.path.samestat(before, opened),
                "input changed before open")
        result = inspect(Reader(fd, opened.st_size))
        after = os.fstat(fd)
        require((opened.st_size, opened.st_mtime_ns, opened.st_ctime_ns) ==
                (after.st_size, after.st_mtime_ns, after.st_ctime_ns), "input changed during read")
        return result
    finally:
        os.close(fd)


def thread_entry(reader, start, length, tag):
    # One or more flavor/count records, with counts measured in uint32 words.
    # Skip non-GPR states without reading their bytes. Report the PC, not SP,
    # flags or register contents. Never strip high bits from the raw PC.
    end = start + length
    cursor = start + 8
    entry = None
    for _ in range(8):
        require(cursor + 8 <= end, "short thread state")
        flavor, count = struct.unpack("<II", reader.get(cursor, 8))
        cursor += 8
        require(count and 4 * count <= end - cursor, "invalid thread state span")
        if flavor == 6:
            require(count == 68 and entry is None, "invalid ARM64 thread state")
            pc, = struct.unpack("<Q", reader.get(cursor + 32 * 8, 8))
            entry = {"command": tag, "flavor": flavor, "count": count, "pc": hex(pc)}
        cursor += count * 4
        if cursor == end:
            require(entry is not None, "missing ARM64 thread state")
            return entry
    raise Invalid("too many thread states")


class LoaderProfile:
    """Recognize some hard failures of image/mp_image.c, never authorize execution."""

    def __init__(self, raw, kind, flags, reserved, count, size, universal):
        self.blockers = set()
        self.seen = set()
        if universal:
            self.blockers.add("requires-thin-image")
        if kind != 7:
            self.blockers.add("not-mh-dylinker")
        if raw:
            self.blockers.add("unsupported-arm64e" if raw & 0xFFFFFF == 2 else "unsupported-subtype")
        if flags != 1 or reserved:
            self.blockers.add("unsupported-header-flags")
        if size > 4 * 1024 * 1024 or count > 128:
            self.blockers.add("fixture-limits-exceeded")

    def once(self, label):
        if label in self.seen:
            self.blockers.add("duplicate-" + label)
        self.seen.add(label)

    def command(self, reader, at, tag, length):
        if tag == 0x19:  # LC_SEGMENT_64; inspect labels/counts only, never payloads.
            require(length >= 72, "short segment command")
            name = reader.get(at + 8, 16)
            count, = struct.unpack("<I", reader.get(at + 64, 4))
            require(length == 72 + 80 * count, "invalid section table extent")
            if name == b"__TEXT".ljust(16, b"\0"):
                self.once("text")
                if count > 1:
                    self.blockers.add("extra-sections")
                if not count or reader.get(at + 72, 32) != struct.pack("<16s16s", b"__text", b"__TEXT"):
                    self.blockers.add("unsupported-text-layout")
            elif name == b"__LINKEDIT".ljust(16, b"\0"):
                self.once("linkedit")
                if count:
                    self.blockers.add("extra-sections")
            else:
                self.blockers.add("extra-segments")
        elif tag == 0xF:  # LC_ID_DYLINKER, compare in place, never emit a path.
            self.once("loader-id")
            if length != 32 or reader.get(at + 8, 24) != struct.pack("<I20s", 12, b"/usr/lib/dyld"):
                self.blockers.add("unsupported-loader-id")
        elif tag == 0x32:  # LC_BUILD_VERSION
            self.once("build-version")
            require(length >= 24, "short build version")
            platform, minimum, _, tools = struct.unpack("<4I", reader.get(at + 8, 16))
            require(length == 24 + 8 * tools, "invalid build tool span")
            if platform != 1 or not minimum:
                self.blockers.add("unsupported-platform-or-version")
        elif tag == 5:  # LC_UNIXTHREAD; the PC is read separately below.
            self.once("unixthread")
            if length != 288:
                self.blockers.add("unsupported-thread-layout")
        elif tag == 0x1B:
            # LC_UUID is accepted for apps and dylibs, not on the loader path.
            self.blockers.add("loader-lc-uuid-unsupported")
        elif tag == 0x80000034:
            require(length == 16, "invalid chained fixups command")
            self.blockers.add("loader-chained-fixups-unsupported")
        else:
            self.blockers.add("unsupported-load-command")

    def finish(self, entry):
        required = {"text", "linkedit", "loader-id", "build-version", "unixthread"}
        self.blockers.update("missing-" + label for label in required - self.seen)
        if entry and entry["command"] == "LC_UNIXTHREAD":
            pc = int(entry["pc"], 16)
            if not pc or pc % 4:
                self.blockers.add("invalid-thread-pc")
        return sorted(self.blockers)


def arm_slice(reader, base, size, outer=None, loader=False):
    require(size >= 32, "short Mach-O header")
    magic, cpu, raw, kind, count, span, flags, reserved = struct.unpack("<8I", reader.get(base, 32))
    require(magic == 0xFEEDFACF and cpu == ARM64, "not a thin ARM64 Mach-O")
    subtype = raw & 0x00FFFFFF
    if outer is not None:
        require(subtype == (outer & 0x00FFFFFF), "fat and Mach-O subtypes disagree")
    require(0 < count <= MAX_COMMANDS and count * 8 <= span <= min(1 << 20, size - 32),
            "invalid load command extent")
    profile = LoaderProfile(raw, kind, flags, reserved, count, size, outer is not None) if loader else None
    cursor = base + 32
    end = cursor + span
    ident = entry = None
    for _ in range(count):
        require(cursor + 8 <= end, "truncated load command")
        tag, length = struct.unpack("<II", reader.get(cursor, 8))
        require(8 <= length <= end - cursor and not length % 8, "invalid load command size")
        if profile is not None:
            profile.command(reader, cursor, tag, length)
        if tag == 0x1B:  # LC_UUID
            require(length == 24 and ident is None, "invalid or duplicate UUID")
            ident = str(UUID(bytes=reader.get(cursor + 8, 16)))
        elif tag == 0x80000028:  # LC_MAIN
            require(length == 24 and entry is None, "invalid or duplicate entry")
            offset, stack = struct.unpack("<QQ", reader.get(cursor + 8, 16))
            require(32 + span <= offset <= size - 4 and not offset % 4, "invalid entry file offset")
            entry = {"command": "LC_MAIN", "entryoff": hex(offset), "stacksize": hex(stack)}
        elif tag in (4, 5):
            require(entry is None, "duplicate entry")
            entry = thread_entry(reader, cursor, length, "LC_THREAD" if tag == 4 else "LC_UNIXTHREAD")
        cursor += length
    require(cursor == end, "load command count mismatch")
    status = "arm64-fixture-only" if raw == 0 else (
        "unsupported-arm64e" if subtype == 2 else "unsupported-subtype")
    result = {"uuid": ident, "raw_subtype": f"0x{raw:08x}", "runtime_subtype": status,
              "filetype": kind, "entry": entry}
    if profile is not None:
        result["blockers"] = profile.finish(entry)
    return result


def image_info(reader, loader=False):
    fmt = FAT.get(reader.get(0, 4))
    if fmt is None:
        return [arm_slice(reader, 0, reader.size, loader=loader)]
    width = struct.calcsize(fmt)
    count, = struct.unpack(fmt[0] + "I", reader.get(4, 4))
    table_end = 8 + count * width
    require(0 < count <= 32 and table_end <= reader.size, "invalid fat table")
    bounds, selected = [], []
    for index in range(count):
        fields = struct.unpack(fmt, reader.get(8 + index * width, width))
        cpu, raw, offset, size, align = fields[:5]
        require(len(fields) == 5 or not fields[5], "reserved fat field set")
        require(align <= 31 and offset % (1 << align) == 0 and offset >= table_end and
                0 < size <= reader.size - offset, "invalid fat slice span")
        require(all(offset + size <= a or b <= offset for a, b in bounds), "overlapping fat slices")
        bounds.append((offset, offset + size))
        if cpu == ARM64:
            selected.append((offset, size, raw))
    require(selected, "no ARM64 slice")
    return [arm_slice(reader, *s, loader=loader) for s in selected]


def loader_info(reader):
    # A negative inventory only: absence of a known blocker proves nothing.
    return {"status": "not-admitted", "slices": image_info(reader, loader=True)}


def cache_uuid(reader):
    require(reader.get(0, 16) in (b"dyld_v1   arm64\0", b"dyld_v1  arm64e\0"),
            "unrecognized ARM64 cache header")
    offset, count = struct.unpack("<II", reader.get(16, 8))
    require(offset >= 104 and offset % 4 == 0 and 0 < count <= 4096 and
            offset + count * 32 <= reader.size, "invalid cache mapping table extent")
    ident = UUID(bytes=reader.get(88, 16))
    require(ident.int, "missing cache UUID")
    return str(ident)


class Arguments(argparse.ArgumentParser):
    def error(self, message):
        self.exit(2, "preflight: invalid arguments; use --help\n")


def main(argv=None):
    parser = Arguments(description=__doc__, allow_abbrev=False)
    parser.add_argument("--build", required=True, help="Explicit macOS build, e.g. 25G83, or fixture")
    parser.add_argument("--image", action="append", default=[], help="One image; repeat up to 8 times")
    parser.add_argument("--loader", action="append", default=[], metavar="PATH",
                        help="One bootstrap dyld candidate; report known blockers only, never admit")
    parser.add_argument("--cache", help="Optional single dyld cache file for UUID only")
    args = parser.parse_args(argv)
    if len(args.loader) > 1 or not 1 <= len(args.image) + len(args.loader) <= MAX_IMAGES:
        parser.error("invalid image count")
    if not re.fullmatch(r"(?:[0-9]{1,4}[A-Z][0-9]{1,6}[a-z]?|fixture)", args.build):
        parser.error("invalid build or count")
    report = {"build": args.build, "images": []}
    label = "image"
    try:
        for i, path in enumerate(args.image, 1):
            label = f"image {i}"
            report["images"].append(inspect_path(path, image_info))
        if args.loader:
            label = "loader"
            report["loader"] = inspect_path(args.loader[0], loader_info)
        if args.cache is not None:
            label = "cache"
            report["cache_uuid"] = inspect_path(args.cache, cache_uuid)
    except (Invalid, OSError, ValueError, struct.error) as exc:
        message = str(exc) if isinstance(exc, Invalid) else "cannot inspect input"
        print(f"preflight: {label}: {message}", file=sys.stderr)
        return 1
    print(json.dumps(report, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
