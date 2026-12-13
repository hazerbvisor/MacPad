#!/usr/bin/env python3
"""Stage or verify the three data files used by the offline ARM64 replay."""

import hashlib
import re
import stat
import struct
import sys
from pathlib import Path

APP, LIB, TRACE = "mp-probe", "libMacPadProbe.dylib", "blocks.hex"
NAMES = (APP, LIB, TRACE)
MAX_BLOCKS = 1024  # TRACE_LIMIT in tests/dynamic/main.c
MAX_LINE = 512    # 64 little-endian ARM64 instructions, in hex


def checked(path, name):
    limit = (MAX_LINE + 1) * MAX_BLOCKS if name == TRACE else 4 * 1024 * 1024
    if not stat.S_ISREG(path.lstat().st_mode):
        raise ValueError(f"{path}: expected a regular file, not a link or directory")
    with path.open("rb") as src:
        data = src.read(limit + 1)
    if not 0 < len(data) <= limit:
        raise ValueError(f"{path}: expected 1..{limit} bytes")
    if name == TRACE:
        if not data.endswith(b"\n") or data.count(b"\n") > MAX_BLOCKS:
            raise ValueError(f"{path}: expected 1..{MAX_BLOCKS} LF-terminated blocks")
        for i, line in enumerate(data[:-1].split(b"\n"), 1):
            if len(line) > MAX_LINE or len(line) % 8 or not re.fullmatch(b"[0-9a-f]+", line):
                raise ValueError(f"{path}:{i}: expected 1..64 lowercase hex words")
    else:
        # Only distinguish the expected thin arm64 image types here. The
        # mapped probe harness handles load commands, linking and execution.
        header = struct.pack("<IIII", 0xfeedfacf, 0x0100000c, 0, 2 if name == APP else 6)
        if len(data) < 32 or not data.startswith(header):
            raise ValueError(f"{path}: wrong Mach-O header for {name}")
    return data


def receipt(directory):
    if not stat.S_ISDIR(directory.lstat().st_mode):
        raise ValueError(f"{directory}: expected a directory, not a link")
    if {p.name for p in directory.iterdir()} != set(NAMES):
        raise ValueError(f"{directory}: expected exactly {', '.join(NAMES)}")
    digest = hashlib.sha256()
    for name in NAMES:
        checksum = hashlib.sha256(checked(directory / name, name)).hexdigest()
        digest.update(f"{checksum}  {name}\n".encode("ascii"))
    return digest.hexdigest()


def main(args):
    if len(args) == 4 and args[0] == "pack":
        images, trace, out = map(Path, args[1:])
        payload = {n: checked(trace if n == TRACE else images / n, n) for n in NAMES}
        out.mkdir(parents=True)  # Never merge into an old staging directory.
        for name, data in payload.items():
            with (out / name).open("xb") as dst:
                dst.write(data)  # Fresh non-executable files, no source modes.
        print(receipt(out))
    elif len(args) == 3 and args[0] == "verify":
        if not re.fullmatch("[0-9a-f]{64}", args[2]):
            raise ValueError("expected the producer's lowercase SHA-256 receipt")
        if receipt(Path(args[1])) != args[2]:
            raise ValueError("replay payload does not match the producer's receipt")
        print("PASS: linked guest images and block capture match the producer")
    else:
        raise SystemExit("usage: handoff.py pack IMAGE_DIR TRACE_FILE NEW_DIR\n"
                         "       handoff.py verify PAYLOAD_DIR EXPECTED_SHA256")


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (OSError, ValueError) as error:
        sys.exit(f"handoff: {error}")
