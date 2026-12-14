#!/usr/bin/env python3
"""Inventory an explicitly supplied local macOS dyld cache set. Never load or run it."""
import importlib.util
import json
from pathlib import Path
import re
import struct
import sys
from uuid import UUID

# Use the same bounded pread path as the image tool, including under python -I.
spec = importlib.util.spec_from_file_location("pf", Path(__file__).resolve().with_name("macpad_preflight.py"))
pf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pf)
require = pf.require
MAX_FILES = 128
MAX_MAPS = 32
MAX_U64 = (1 << 64) - 1
MAGIC = {b"dyld_v1   arm64\0": "arm64", b"dyld_v1  arm64e\0": "arm64e"}


def read(reader, at, fmt):
    return struct.unpack("<" + fmt, reader.get(at, struct.calcsize("<" + fmt)))


def uuid_at(reader, at):
    ident = UUID(bytes=reader.get(at, 16))
    require(ident.int, "missing UUID")
    return str(ident)


def inspect_dyld(reader, index, mapping, meta_end, mh, entry):
    """Only inspect the cache's embedded loader header and load commands."""
    addr, length, offset, _, initial = mapping
    require(initial == 5 and mh % 4 == 0 and entry % 4 == 0 and
            mh + 32 <= entry <= addr + length - 4, "bad in-cache dyld span")
    at = offset + mh - addr
    require(at >= meta_end, "in-cache dyld overlaps metadata")
    available = addr + length - mh
    command_bytes, = read(reader, at + 20, "I")
    require(32 + command_bytes <= entry - mh, "in-cache dyld entry overlaps commands")
    image = pf.arm_slice(reader, at, available)
    require(image["filetype"] == 7 and image["uuid"] and UUID(image["uuid"]).int,
            "expected embedded MH_DYLINKER with UUID")
    # The cache builder adjusts LC_UNIXTHREAD's PC to an unslid address.
    state = image["entry"]
    if state is not None:
        require(state["command"] == "LC_UNIXTHREAD" and int(state["pc"], 16) == entry,
                "in-cache dyld thread PC mismatch")
    return {"member": index, "uuid": image["uuid"], "raw_subtype": image["raw_subtype"],
            "header_file_offset": hex(at), "entry_file_offset": hex(offset + entry - addr),
            "thread_pc_checked": state is not None}


def inspect_v5(reader, start, stop, row, region_base, summary):
    """Read just the v5 header and page starts. No fixup words or pointer chains."""
    require(stop - start >= 24, "truncated v5 header")
    page, count, value_add = read(reader, start + 4, "II4xQ")
    addr, size, offset = row[:3]
    require(page == 0x4000 and (addr | offset | region_base) % page == 0 and
            size == page * count and stop - start == 24 + 2 * count and
            value_add == region_base, "invalid v5 slide geometry")
    require(2 * count <= reader.remaining, "metadata read budget exceeded")
    starts = 0
    for at in range(start + 24, stop, 32):
        chunk = reader.get(at, min(stop - at, 32))
        for delta, in struct.iter_unpack("<H", chunk):
            if delta == 0xffff:
                continue
            require(delta % 8 == 0 and delta <= page - 8, "invalid v5 page start")
            starts += 1
    summary["mappings"] += 1
    summary["pages"] += count
    summary["pages_with_starts"] += starts


def mappings(reader, table, count, base, end, *, region_base=None, v5=None):
    """Cross-check the ordinary and slide mapping arrays, without applying a slide."""
    slides, n = read(reader, 312, "II")
    require(0 < count <= MAX_MAPS and n == count and slides % 8 == 0 and
            table + 32 * count <= slides and slides + 56 * count <= reader.size,
            "invalid mapping tables")
    rows, slide_ranges = [], []
    previous, file_end, auth = base, 0, False
    for i in range(count):
        row = read(reader, table + i * 32, "QQQII")
        addr, size, offset, maximum, initial = row
        require(previous <= addr and 0 < size <= end - addr and offset == file_end
                and size <= reader.size - offset, "bad mapping span")
        require(maximum in (1, 3, 5) and initial & 1 and not initial & ~maximum,
                "bad mapping protections")
        at = slides + i * 56
        a, b, c, info = read(reader, at, "QQQQ")
        length, flags, x, y = read(reader, at + 32, "QQII")
        require((a, b, c, x, y) == row, "mapping tables disagree")
        auth |= bool(flags & 1)
        if v5 is not None:
            require(bool(length or info) == (maximum == 3), "v5 data mapping mismatch")
        if length or info:
            require(info and length >= 4, "invalid slide info size")
            slide_ranges.append((info, info + length, row))
        previous, file_end = addr + size, offset + size
        rows.append(row)
    meta_end = slides + 56 * count
    require(rows[0][0] == base and rows[0][1] >= meta_end, "bad first mapping")
    versions = set()
    if slide_ranges:
        # SharedCacheRuntime translates each slide record through final LINKEDIT.
        require(count > 1 and rows[-1][3] == 1, "missing read-only slide mapping")
        minimum = rows[-1][2]
        for start, stop, row in sorted(slide_ranges):
            require(minimum <= start and stop <= file_end, "bad slide info span")
            version, = read(reader, start, "I")
            require(version != 0, "missing slide version")
            if v5 is not None:
                require(version == 5, "expected v5 slide information")
                inspect_v5(reader, start, stop, row, region_base, v5)
            versions.add(version)
            minimum = stop
    return rows, meta_end, sorted(versions), auth


def inventory(args, *, after_member=None, check_v5=False):
    # Opt in only at this CLI. Do not change the identity7 observation schema.
    v5 = None
    if check_v5:
        require(not args.list_only, "v5 requires a complete set")
        v5 = {"profile": "arm64e-page-starts-v1", "mappings": 0, "pages": 0, "pages_with_starts": 0}
    members, expected, ranges = [], [], []
    result = {"status": "not-admitted", "build": args.build, "members": members,
              "declared_children": expected, "dyld": None, "scope": "declarations" if args.list_only else "set"}

    def inspect(reader):
        index = len(members)
        magic = reader.get(0, 16)
        require(magic in MAGIC, "not an ARM64 cache")
        header, count = read(reader, 16, "II")
        require(400 <= header <= 1024 and not header % 8, "unsupported cache header")
        ident = uuid_at(reader, 88)
        kind, = read(reader, 104, "Q")
        require(kind <= 2, "unsupported cache type")
        subtype = read(reader, 456, "I")[0] if header > 456 else None
        platform, flags = read(reader, 216, "II")
        require(platform == 1 and not flags & (1 << 9), "not a macOS device cache")
        start, size, slide = read(reader, 224, "QQQ")
        children, number = read(reader, 392, "II")
        mh, entry = read(reader, 120, "QQ")
        if index == 0:
            if v5 is not None:
                require(MAGIC[magic] == "arm64e", "expected arm64e for v5")
            require(start and size and start + size + slide <= MAX_U64, "bad shared region")
            require(not args.main_uuid or ident == args.main_uuid, "main UUID mismatch")
            require(number < MAX_FILES, "too many cache members")
            require(args.list_only or number == len(args.member), "wrong number of cache members")
            require((not mh and not entry) or (start <= mh < entry <= start + size - 4),
                    "bad in-cache dyld addresses")
            result.update(arch=MAGIC[magic], cache_type=kind, base=hex(start), size=hex(size),
                          max_slide=hex(slide), dyld_header=hex(mh), dyld_entry=hex(entry))
        else:
            child = expected[index - 1]
            require(ident == child["uuid"], "member UUID or order mismatch")
            require(MAGIC[magic] == result["arch"] and kind == result["cache_type"],
                    "cache families disagree")
            require(not number and not mh and not entry, "nested subcache or loader declaration")
            # Child headers describe their own base, not the main region. A
            # zero sharedRegionSize is normal for builder-produced children.
            require(start == int(result["base"], 16) + int(child["vm_offset"], 16),
                    "member VM offset mismatch")
            mh, entry = int(result["dyld_header"], 16), int(result["dyld_entry"], 16)
        end = int(result["base"], 16) + int(result["size"], 16)
        rows, meta_end, versions, auth = mappings(
            reader, header, count, start, end, region_base=int(result["base"], 16), v5=v5)
        if number:
            width = 56 if header > 456 else 24
            require(children >= meta_end and children + width * number <= rows[0][1],
                    "bad member table span")
            meta_end = children + width * number
            seen, offsets = {ident}, set()
            for i in range(number):
                at = children + width * i
                uuid = uuid_at(reader, at)
                delta, = read(reader, at + 16, "Q")
                require(uuid not in seen and rows[0][1] <= delta < size and delta not in offsets,
                        "duplicate or invalid member")
                seen.add(uuid)
                offsets.add(delta)
                expected.append({"uuid": uuid, "vm_offset": hex(delta)})
                # Never read a file suffix or treat cache bytes as filenames.
        for row in rows:
            addr, length = row[:2]
            ranges.append((addr, addr + length))
            if not args.list_only and addr <= mh < addr + length:
                require(result["dyld"] is None, "ambiguous in-cache dyld")
                result["dyld"] = inspect_dyld(reader, index, row, meta_end, mh, entry)
        members.append({"uuid": ident, "cache_subtype": subtype, "mappings": count,
                        "auth_data": auth, "slide_versions": versions})
        # The separate, opt-in identity check hashes the same still-open fd.
        if after_member is not None:
            after_member(index, reader)

    for index, path in enumerate([args.main] + args.member):
        try:
            pf.inspect_path(path, inspect)
        except (pf.Invalid, OSError, ValueError, struct.error) as exc:
            reason = str(exc) if isinstance(exc, pf.Invalid) else "cannot inspect input"
            raise pf.Invalid(f"member {index}: {reason}") from None
    previous = 0
    for start, end in sorted(ranges):
        require(previous <= start, "cache members overlap")
        previous = end
    if not args.list_only and int(result["dyld_header"], 16):
        require(result["dyld"] is not None, "unmapped in-cache dyld")
    if args.loader_uuid:
        require(result["dyld"] and result["dyld"]["uuid"] == args.loader_uuid,
                "embedded loader UUID mismatch or absent")
    if v5 is not None:
        require(v5["mappings"], "no v5 data mappings")
        result["slide_v5"] = v5
    return result


def expected_uuid(value):
    ident = UUID(value)
    if not ident.int:
        raise ValueError("empty UUID")
    return str(ident)


def main(argv=None):
    parser = pf.Arguments(description=__doc__, allow_abbrev=False)
    parser.add_argument("--build", required=True, help="Caller-provided macOS build or fixture")
    parser.add_argument("--main", required=True, help="Explicit main cache path")
    parser.add_argument("--member", action="append", default=[], help="Repeat for each child in table order")
    parser.add_argument("--list-only", action="store_true", help="Inventory declarations in main only")
    parser.add_argument("--check-v5", action="store_true", help="Validate arm64e v5 slide page starts")
    parser.add_argument("--main-uuid", type=expected_uuid, help="Expected main cache UUID")
    parser.add_argument("--loader-uuid", type=expected_uuid, help="Expected standalone dyld image UUID")
    args = parser.parse_args(argv)
    if (not re.fullmatch(r"(?:[0-9]{1,4}[A-Z][0-9]{1,6}[a-z]?|fixture)", args.build)
            or len(args.member) >= MAX_FILES
            or (args.list_only and (args.member or args.loader_uuid or args.check_v5))):
        parser.error("invalid build, count or mode")
    try:
        report = inventory(args, check_v5=args.check_v5)
    except pf.Invalid as exc:
        print(f"cache inventory: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(report, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
