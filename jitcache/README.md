# ARM64 translation data cache

One host-owned cache per guest address space. Initialize before use and call
`mp_jitcache_invalidate` when replacing an image or changing mappings. The
dispatcher must still fetch and authorize instruction bytes on every lookup.
There is no executable allocator or JIT permission change. Returned bytes are
for inspection, **not** a function pointer.

Eight direct-mapped slots store up to 64 arithmetic instructions each. A hash
selects a slot; mode, image epoch, length and every instruction byte must match
for a hit. This is valid only for the existing position-independent emitter.
A PC-dependent translation would require that PC in the key too.

Hits, successfully emitted misses, replacements, rejected requests and
invalidations have saturating counters. Invalid input never replaces a slot.
The caller must serialize all access and copy any output it needs to retain.
Run `sh jitcache/test.sh` to check exact output, collisions, invalidation,
limits and a dispatcher observer that returns to the interpreter.
