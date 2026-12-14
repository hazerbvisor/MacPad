"""Compare explicit local loader/cache content. Never execute it or authorize a guest."""
from dataclasses import dataclass
import hashlib
import hmac
import importlib.util
from io import BytesIO
import json
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
from types import SimpleNamespace

spec = importlib.util.spec_from_file_location(
    "cache", Path(__file__).resolve().parents[1] / "macpad_cache_inventory.py")
cache = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cache)
pf = cache.pf
require = pf.require
CHUNK = 256 * 1024
MAX_STANDALONE = 64 << 20
MAX_SET = 32 << 30
BUILD = re.compile(r"(?:[0-9]{1,4}[A-Z][0-9]{1,6}[a-z]?|fixture)")
DIGEST = re.compile(r"[0-9a-f]{64}")


def stamp(s):
    require(stat.S_ISREG(s.st_mode) and s.st_size > 0, "regular files required")
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns


def hashes(reader, start=0, size=0, *, capture=None, region=None):
    """Hash a whole file and, if requested, its selected slice in the same pass."""
    require(0 <= start < reader.size and 0 <= size <= reader.size - start)
    whole, thin = hashlib.sha256(), hashlib.sha256()
    for at in range(0, reader.size, CHUNK):
        n = min(CHUNK, reader.size - at)
        block = os.pread(reader.fd, n, at)
        require(len(block) == n, "short content read")
        whole.update(block)
        if capture is not None:
            capture.write(block)
        if at == 0 and region is not None:
            # Read the main cache bounds from the very block we just hashed.
            require(n >= 248, "short main cache header")
            region.extend(struct.unpack_from("<QQQ", block, 224))
        lo, hi = max(at, start), min(at + n, start + size)
        if lo < hi:
            thin.update(memoryview(block)[lo - at:hi - at])
    result = {"file_size": reader.size, "file_sha256": whole.hexdigest()}
    if size:
        result["slice_sha256"] = thin.hexdigest()
    return result


def _observe(helper, args, capture, region):
    paths = [args.loader, args.main] + args.member
    before = [stamp(os.lstat(p)) for p in paths]
    require(len({s[:2] for s in before}) == len(paths), "repeated input")
    require(before[0][2] <= MAX_STANDALONE and sum(s[2] for s in before) <= MAX_SET,
            "input size limit exceeded")

    def standalone(reader):
        require(stamp(os.fstat(reader.fd)) == before[0], "loader changed")
        run = subprocess.run([helper], stdin=reader.fd, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, timeout=15, check=False)
        require(not run.stderr and run.returncode in (0, 1), "profile helper failed")
        require(run.returncode == 0, "unsupported or ambiguous standalone profile")
        image = json.loads(run.stdout)
        image.update(hashes(reader, image["slice_offset"], image["slice_size"], capture=capture))
        return image

    loader = pf.inspect_path(args.loader, standalone)
    content = []

    def scan_member(index, reader):
        require(stamp(os.fstat(reader.fd)) == before[index + 1], "member changed")
        content.append(hashes(reader, region=region if index == 0 else None))

    args.loader_uuid = loader["uuid"]
    args.main_uuid = None
    args.list_only = False
    info = cache.inventory(args, after_member=scan_member)
    if region is not None:
        require(region == [int(info[k], 16) for k in ("base", "size", "max_slide")],
                "main cache region changed")
    require(info["arch"] == "arm64e" and info["dyld"]["raw_subtype"] == loader["raw_subtype"],
            "cache ABI mismatch")
    require(len(content) == len(info["members"]) == len(paths) - 1, "incomplete cache set")
    for i, m in enumerate(info["members"]):
        require(m["uuid"] != loader["uuid"], "cache and loader UUID collision")
        m["vm_offset"] = info["declared_children"][i - 1]["vm_offset"] if i else "0x0"
        m.update(content[i])
    require(before == [stamp(os.lstat(p)) for p in paths], "input set changed")
    selected = {k: info[k] for k in ("arch", "cache_type", "members", "dyld")}
    return {"schema": "macpad-identity7-v1", "build": args.build, "loader": loader,
            "cache": selected}


def observe(helper, args):
    return _observe(helper, args, None, None)


def _compare(evidence, expected):
    encoded = json.dumps(evidence, sort_keys=True, separators=(",", ":")).encode("ascii")
    fingerprint = hashlib.sha256(encoded).digest()
    if expected is not None:
        require(hmac.compare_digest(expected, fingerprint.hex()), "evidence fingerprint mismatch")
    return encoded, fingerprint


@dataclass(frozen=True, repr=False, eq=False)
class LoaderSnapshot:
    """Local data only. Not a credential, permission or cache snapshot."""
    wrapper: bytes
    evidence_json: bytes
    evidence_sha256: bytes
    cache_base: int
    cache_size: int
    cache_max_slide: int


def checked_snapshot(helper, *, expected, build, loader, main, members):
    """Retain the immutable wrapper only for a matching independently pinned set.

    Supply the trusted local profile helper, not a path from candidate metadata.
    The caller owns reference authentication, authorization, and checking the
    exact retained bytes with the consumer's profile. Never reopen by path.
    """
    require(type(expected) is str and DIGEST.fullmatch(expected), "invalid reference fingerprint")
    require(type(build) is str and BUILD.fullmatch(build), "invalid reference build")
    require(type(members) in (tuple, list) and len(members) < cache.MAX_FILES,
            "invalid cache member list")
    args = SimpleNamespace(build=build, loader=loader, main=main, member=list(members))
    region = []
    with BytesIO() as capture:
        evidence = _observe(helper, args, capture, region)
        encoded, fingerprint = _compare(evidence, expected)
        wrapper = capture.getvalue()
    # Recheck the object actually returned, including FAT padding. The cache
    # was streamed only and must be independently reverified before any use.
    image = evidence["loader"]
    start, size = image["slice_offset"], image["slice_size"]
    require(len(wrapper) == image["file_size"] and 0 < size <= len(wrapper) - start and
            hashlib.sha256(wrapper).hexdigest() == image["file_sha256"] and
            hashlib.sha256(memoryview(wrapper)[start:start + size]).hexdigest() == image["slice_sha256"],
            "retained wrapper mismatch")
    return LoaderSnapshot(wrapper, encoded, fingerprint, *region)


def main(helper, argv):
    parser = pf.Arguments(prog="sh tools/identity7/check.sh", description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--observe", action="store_true", help="Print untrusted local observations")
    mode.add_argument("--expect", metavar="SHA256", help="Compare with independent evidence digest")
    parser.add_argument("--build", required=True, help="Caller-supplied source build, not attested")
    parser.add_argument("--loader", required=True, help="Standalone loader")
    parser.add_argument("--main", required=True, help="Main cache")
    parser.add_argument("--member", action="append", default=[], help="Each child in table order")
    args = parser.parse_args(argv)
    if (not BUILD.fullmatch(args.build)
            or len(args.member) >= cache.MAX_FILES
            or (args.expect is not None and not DIGEST.fullmatch(args.expect))):
        parser.error("invalid build, count or fingerprint")
    try:
        evidence = observe(helper, args)
        _, fingerprint = _compare(evidence, args.expect)
    except (OSError, ValueError, pf.Invalid, subprocess.SubprocessError) as exc:
        reason = str(exc) if isinstance(exc, pf.Invalid) else "cannot check input set"
        print(f"identity7: not-admitted: {reason}", file=sys.stderr)
        return 1
    result = {"status": "not-admitted", "comparison": "none" if args.observe else "match",
              "build_source": "caller", "evidence_sha256": fingerprint.hex(), "evidence": evidence}
    print(json.dumps(result, sort_keys=True, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Run check.sh")
    sys.exit(main(sys.argv[1], sys.argv[2:]))
