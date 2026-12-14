"""Original loader variants for isolated entry proofs. Never read guest files."""
from hashlib import sha256
import importlib.util
import json
from pathlib import Path
from struct import pack, pack_into
import sys
from tempfile import TemporaryDirectory
from uuid import UUID

PAGE, ENTRY = 16384, 0x4230
CPU, SUB = 0x0100000C, 0x80000002
OFFSET = 2 * PAGE


def thin():
    data = bytearray(9 * PAGE)
    commands = []

    def segment(name, start, pages, prot, flags, sections):
        tail = b"".join(pack("<16s16sQQ8I", section, name, base, size,
                             0 if attr == 1 else base, 2, 0, 0, attr, 0, 0, 0)
                        for section, base, size, attr in sections)
        commands.append(pack("<II16s4Q4I", 0x19, 72 + len(tail), name,
                             start * PAGE, pages * PAGE, start * PAGE, pages * PAGE,
                             prot, prot, len(sections), flags) + tail)

    segment(b"__TEXT", 0, 2, 5, 0, [
        (b"__text", ENTRY - 4, 16, 0x80000400), (b"__const", ENTRY + 12, 4, 0),
        (b"__cstring", ENTRY + 16, 4, 2), (b"__a", ENTRY + 20, 4, 0),
        (b"__b", ENTRY + 24, 4, 0)])
    segment(b"__DATA_CONST", 2, 1, 3, 16, [(b"__const", 2 * PAGE, 64, 0)])
    segment(b"__AUTH_CONST", 3, 2, 3, 0, [
        (b"__a", 3 * PAGE, 64, 0), (b"__b", 4 * PAGE, 64, 0)])
    for p, name in ((5, b"__DATA"), (6, b"__DATA_DIRTY")):
        segment(name, p, 1, 3, 0, [
            (b"__data", p * PAGE, 64, 0), (b"__b", p * PAGE + 64, 64, 0),
            (b"__bss", p * PAGE + 128, 64, 1), (b"__zero", p * PAGE + 192, 64, 1)])
    segment(b"__TPRO_CONST", 7, 1, 3, 4, [
        (b"__a", 7 * PAGE, 8, 0), (b"__b", 7 * PAGE + 8, 8, 0)])
    segment(b"__LINKEDIT", 8, 1, 1, 0, [])

    # Auxiliary envelopes only. No real signature, Apple metadata or binaries.
    link = 8 * PAGE
    commands.extend([
        pack("<IIII", 0x80000034, 16, link, 176),
        pack("<IIII", 0x80000033, 16, link + 176, 8),
        pack("<6I", 2, 24, link + 184, 1, link + 200, 8),
        pack("<II72x", 0xB, 80), pack("<III20s", 15, 32, 12, b"/usr/lib/dyld"),
        pack("<II16s", 0x1B, 24, UUID(int=4).bytes),
        pack("<8I", 0x32, 32, 1, 0xC0000, 0xD0000, 1, 3, 1),
        pack("<IIQ", 0x2A, 16, 1), pack("<IIII256xQ8x", 5, 288, 6, 68, ENTRY),
        pack("<4I", 0x1E, 16, link + 208, 8), pack("<4I", 0x26, 16, link + 216, 8),
        pack("<4I", 0x29, 16, 0, 0), pack("<4I", 0x1D, 16, link + 224, PAGE - 224)])
    block = b"".join(commands)
    pack_into("<8I", data, 0, 0xFEEDFACF, CPU, SUB, 7, len(commands), len(block), 0x85, 0)
    data[32:32 + len(block)] = block
    pack_into("<4I", data, ENTRY - 4, 0xD503201F, 0x910003E0, 0xD4200000, 0xD65F03C0)
    pack_into("<7I", data, link, 0, 32, 176, 176, 0, 1, 0)
    pack_into("<8I", data, link + 32, 7, 0, 32, 56, 88, 112, 0, 0)
    for page, offset, first in ((2, 64, 16), (3, 88, 0), (5, 120, 0), (6, 144, 16)):
        pack_into("<IHHQIHH", data, link + offset, 26 if page == 3 else 24,
                  PAGE, 12, page * PAGE, 0, 2 if page == 3 else 1, first)
    for p, first in ((2, 16), (3, 0), (4, 0), (5, 0), (6, 16)):
        pack_into("<Q", data, p * PAGE + first, ((1 << 63) if p in (3, 4) else 0) | ENTRY)
    return bytes(data)


def fat():
    # A different CPU occupies the first slice; the unslid PC is NOT a
    # whole-file offset. Neither wrong offset contains the allowed word.
    body = thin()
    head = pack(">12I", 0xCAFEBABE, 2, 0x01000007, 3, PAGE, PAGE, 14,
                CPU, SUB, OFFSET, len(body), 14)
    return head.ljust(OFFSET, b"\x00") + body + b"original-test-tail"


def startup(body, offset, target):
    """Extend only our own __text and move its neighboring sections."""
    data = bytearray(body)
    text = offset + 104
    pack_into("<QQI", data, text + 32, ENTRY - 0x180, 0x1C0, ENTRY - 0x180)
    for index in range(1, 5):
        base = ENTRY + 0x40 + 4 * (index - 1)
        pack_into("<QQI", data, text + index * 80 + 32, base, 4, base)
    # The initial thread state of the thin original is all zeros except
    # for the entry PC. In FAT use distinct full-width integer values and
    # flags. The file SP must not override the checked guest KernelArgs.
    if offset:
        state = offset + 2216 + 16  # after thread command, flavor and count
        pack_into("<32Q", data, state,
                  *(0x1020304050607080 + i * 0x0101010101010101 for i in range(32)))
        pack_into("<I", data, state + 264, 0xA0000000)
    # Stack handoff, alignment, cleared FP/LR, direct branch. The trap just
    # after the prefix and at its destination must never be fetched.
    jump = 0x14000000 | (((target - ENTRY - 16) // 4) & 0x03FFFFFF)
    pack_into("<6I", data, offset + ENTRY, 0x910003E0, 0x927CEC1F, 0xD280001D,
              0xD280001E, jump, 0xD4200000)
    pack_into("<I", data, offset + target, 0xD4200000)
    return bytes(data)


def module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def snapshot(check, cache, helper, body, digest, offset):
    """Pass originals through the same content check as a local snapshot."""
    with TemporaryDirectory() as tmp:
        files = [Path(tmp) / str(i) for i in range(4)]
        files[0].write_bytes(body)
        for i, path in enumerate(files[1:]):
            path.write_bytes(cache.member(i))

        def acquire():
            return check.checked_snapshot(helper, expected=digest, build="fixture",
                                          loader=files[0], main=files[1], members=files[2:])

        saved = acquire()
        # Each file must matter, even changes away from the entry or metadata.
        for i, path in enumerate(files):
            original = path.read_bytes()
            changed = bytearray(original)
            changed[-1 if i else offset + ENTRY] ^= 1
            path.write_bytes(changed)
            try:
                acquire()
            except check.pf.Invalid:
                pass
            else:
                raise ValueError("accepted changed input")
            path.write_bytes(original)
        for path in files:
            path.unlink()
            path.write_bytes(b"replaced")
    # All four names are gone. Only immutable, content-checked bytes remain.
    if (type(saved.wrapper) is not bytes or saved.wrapper != body or
            saved.evidence_sha256.hex() != digest or
            sha256(saved.evidence_json).digest() != saved.evidence_sha256 or
            (saved.cache_base, saved.cache_size, saved.cache_max_slide) !=
            (cache.BASE, 16 * PAGE, PAGE)):
        raise ValueError("wrong identity7 snapshot")
    return saved


def array(name, body):
    print(f"static const uint8_t {name}[{len(body)}] = {{")
    for pos, byte in enumerate(body):
        if byte:
            print(f"    [{pos}] = {byte},")
    print("};")


def initializer(data):
    return "{" + ", ".join(map(str, data)) + "}"


def emit(helper):
    """Emit the pinned references and the separately acquired test snapshots."""
    tools = Path(__file__).resolve().parents[1] / "tools"
    check = module("identity7", tools / "identity7" / "check.py")
    cache = module("fixtures", tools / "test_cache_inventory.py")
    wrapper = fat()
    if (sha256(wrapper).hexdigest() != "b2c3185348f3a18471e0793583d15ea5e80b99ed9135ef7052b739a6169fcefa"
            or sha256(thin()).hexdigest() != "a0941f31cadaf4a5bbe8dc28d770fe53b1cb4920a95bd3d3c582bd9ee39c6b98"):
        raise ValueError("changed test fixture")
    print(f"enum {{ PAGE = {PAGE}, ENTRY = {ENTRY}, OFFSET = {OFFSET}, THIN = {len(thin())} }};")
    array("original", wrapper)
    # Independently pinned variants. One jumps forward to the final instruction
    # of __text and the other backward to its first instruction.
    forward = startup(thin(), 0, ENTRY + 0x3C)
    backward = startup(wrapper, OFFSET, ENTRY - 0x180)
    array("forward_reference", forward)
    array("backward_reference", backward)
    # Fixed identity7-v1 expectations for build 'fixture' and three cache members.
    for name, body, offset, digest in [
        ("thin", thin(), 0, "66e820881dda3e12487a6885b304456b92f452eaaf4b116577a41cb82ee3720d"),
        ("fat", wrapper, OFFSET, "e2f383b2edd70eab00c7f7c357616dc9996949e2d732fdbc8c7a2df75c6fdd5b"),
        ("forward", forward, 0, "04d18ed5a36f201349bd422542666f9aee0380138a4912eaca91e105d06b12ec"),
        ("backward", backward, OFFSET, "3c5ef1319fb5719bfa3c0a18697790f4f1541f421832ac10b25bc374717a8bc2")
    ]:
        array(name + "_pin", bytes.fromhex(digest))
        saved = snapshot(check, cache, helper, body, digest, offset)
        evidence = json.loads(saved.evidence_json)
        image = evidence["loader"]
        array(name + "_data", saved.wrapper)
        print(f"static const mp_entryproof7_pin {name}_identity = {{")
        print("    " + initializer(saved.evidence_sha256) + ",")
        print("    " + initializer(UUID(image["uuid"]).bytes) + ",")
        print("    " + initializer(UUID(evidence["cache"]["members"][0]["uuid"]).bytes) + ",")
        print("    " + ", ".join(str(int(image[k])) for k in
              ("file_size", "slice_offset", "slice_size", "entry_offset")))
        print("};")
        print(f"static const uint64_t {name}_cache[] = {{{saved.cache_base}, {saved.cache_size}}};")
    print("entryproof7: verified four immutable snapshots, 16 changed-input refusals", file=sys.stderr)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Run sh entryproof/test.sh")
    emit(sys.argv[1])
