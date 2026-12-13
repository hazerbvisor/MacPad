# Fixture metadata reader

`mp_macho_parse` reads an in-memory byte sequence and returns **guest**
addresses and file offsets by value. It never opens files, reserves memory,
requests permissions, loads libraries or runs instructions. Unaligned input
is allowed; the caller must pass a valid input span and a separate output.
A nonzero result leaves the output fields zeroed. Use
`mp_macho_strerror(status)` for a short diagnostic.

This is deliberately **not** a general macOS executable loader. The initial
profile is the self-authored fixture emitted by `mp_fixture_build`:

- Thin, little-endian `MH_EXECUTE`, arm64 (not arm64e), no header flags.
- Four load commands: macOS `LC_BUILD_VERSION` without tool records,
  `LC_MAIN` pointing into the instruction section, and two one-section
  `LC_SEGMENT_64` commands. No dynamic loader, relocations, or signatures.
- `__TEXT,__text`: guest read/execute segment at file offset zero, with
  the header and commands preceding the instruction section.
- `__DATA,__data`: guest read/write segment at file offset 16384. The
  backing data can be empty. Unbacked space is logically zero-filled.
- Each segment occupies its own 16 KiB aligned guest page in a 48-bit guest
  address space. Neither guest addresses nor permissions affect host memory.

Build the fixture with a caller-provided buffer of `MP_FIXTURE_CAPACITY`
bytes, an array of host-endian instruction words, and optional data.
Only the returned nonzero length is valid, not the buffer capacity.
Use `image.entry` for the initial guest PC. To inspect just the code bytes,
find the `__TEXT` segment and use `bytes + segment.section_offset` and
`segment.section_size`, **not** the entire file-backed segment. This checks
metadata, not instruction validity, provenance or authenticity.

Run `sh loader/test.sh` from the repository root. The tests use no SDK or
external assets. The field layout follows Apple's
[Mach-O declarations](https://github.com/apple-oss-distributions/xnu/blob/main/EXTERNAL_HEADERS/mach-o/loader.h).
