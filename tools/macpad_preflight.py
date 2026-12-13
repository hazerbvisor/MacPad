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


def arm_slice(reader, base, size, outer=None):
    require(size >= 32, "short Mach-O header")
    magic, cpu, raw, kind, count, span, _, _ = struct.unpack("<8I", reader.get(base, 32))
    require(magic == 0xFEEDFACF and cpu == ARM64, "not a thin ARM64 Mach-O")
    subtype = raw & 0x00FFFFFF
    if outer is not None:
        require(subtype == (outer & 0x00FFFFFF), "fat and Mach-O subtypes disagree")
    require(0 < count <= MAX_COMMANDS and count * 8 <= span <= min(1 << 20, size - 32),
            "invalid load command extent")
    cursor = base + 32
    end = cursor + span
    ident = entry = None
    for _ in range(count):
        require(cursor + 8 <= end, "truncated load command")
        tag, length = struct.unpack("<II", reader.get(cursor, 8))
        require(8 <= length <= end - cursor and not length % 8, "invalid load command size")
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
    return {"uuid": ident, "raw_subtype": f"0x{raw:08x}", "runtime_subtype": status,
            "filetype": kind, "entry": entry}


def image_info(reader):
    fmt = FAT.get(reader.get(0, 4))
    if fmt is None:
        return [arm_slice(reader, 0, reader.size)]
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
    return [arm_slice(reader, *s) for s in selected]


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
    parser.add_argument("--image", action="append", required=True, help="One image; repeat up to 8 times")
    parser.add_argument("--cache", help="Optional single dyld cache file for UUID only")
    args = parser.parse_args(argv)
    if len(args.image) > MAX_IMAGES or not re.fullmatch(r"(?:[0-9]{1,4}[A-Z][0-9]{1,6}[a-z]?|fixture)", args.build):
        parser.error("invalid build or count")
    report = {"build": args.build, "images": []}
    label = "image"
    try:
        for i, path in enumerate(args.image, 1):
            label = f"image {i}"
            report["images"].append(inspect_path(path, image_info))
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
