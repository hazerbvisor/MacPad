# Bootstrap chain inventory

`mp_chain_inventory_read` describes **the original on-disk encoding**, not the
state of running guest memory. Call it with a successfully opened
[`mp_image_open_bootstrap` fixture](README.md). The only bytes inspected
are from the borrowed immutable file. A fresh and a sealed mapping of that
file must return identical inventories, even after changing guest slots.

On success, `slots[0..count)` lists rebases in segment, page and slot order.
Both offsets are byte offsets from the Mach-O header's **guest virtual base**,
not raw file offsets, slid pointers, host addresses or instructions to write.
The same result therefore applies at different guest slides. A failure
clears the whole report, even for a malformed final record.

This narrow profile accepts the following [chained fixup format](https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h)
in [LLD's aligned layout](https://github.com/llvm/llvm-project/blob/main/lld/MachO/SyntheticSections.cpp#L2618-L2699):

- Version zero with no imports, binds, names or compression. Four segment
  indexes and at most 64 KiB of metadata. Ordered records with zero padding.
- Up to 128 naturally aligned 64-bit slots in file-backed `__const` and
  `__data`. A segment can have up to 1024 pages, either 4 or 16 KiB each.
  Internal empty pages are allowed, but no trailing empty pages or secondary
  start lists. Forward steps are encoded in four-byte units and must stay
  in the same page without overlapping the preceding slot.
- Untagged formats 2 (unslid virtual address) and 6 (image-relative offset)
  only, with consistent page size and format across segments. A target must
  denote at least one complete aligned four-byte word inside the original
  code, const or data section. Never accept a header, padding or link-edit
  destination.

The inventory neither applies relocations nor validates instruction behavior.
It does not handle imports, authenticated pointers, arm64e or shared cache
slide tables. It is not a general-purpose loader or a trust check.

Run `sh image/test_chain_inventory.sh` for synthetic cases and, after building
the original probe, `sh image/test_chain_inventory.sh build/self-rebase/mp-rebase`.
The latter verifies two slides and independence from guest memory without
fetching any instructions.
