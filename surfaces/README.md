# Guest pixel exchange

`mp_surface_probe_rgba(out, 16)` runs a built-in ARM64 program through the mapped
interpreter. Guest stores write red and green above blue and white, all opaque.
The two 8-byte rows are 16 bytes apart in guest address space. The padding
is unmapped; a single contiguous read would fail. The probe submits a frame,
acquires it and copies the packed RGBA bytes into caller-owned memory.

The test in `sh surfaces/test.sh` checks those exact bytes. It also simulates
delayed completions, stale deliveries, partial read failures and resizes. This
checks CPU-side transport, not GPU completion, WindowServer or a macOS session.

## Consumer contract

1. Create a queue and retain its current generation. Serialize its calls and
   completion handling on one owner; this is not a lock-free or thread-safe API.
2. Submit increasing, positive frame IDs with that generation. The read callback
   copies one row from checked guest memory, excluding padding. Keep the input
   stable for the duration of the call. No guest address becomes a host pointer.
   A failed submission publishes nothing and does not consume its ID.
3. Acquire the newest pending frame. Older, unacquired frames are dropped. The
   returned pixels are tightly packed, top-left-first RGBA8 unorm. A consumer
   must handle color conversion itself if its destination format is different.
4. Release the frame on the same queue with the original generation and ID when
   its last reader has finished. If the GPU still uses the storage, marshal its
   completion back to the queue's owner before releasing. Never dereference an
   acquired pointer after release.
5. Resize advances the generation, even for the same dimensions. It invalidates
   pending frames and IDs, not storage held by a consumer. Do not display a
   delayed frame from an obsolete generation. Release it normally. Destroy
   returns `MP_SURFACE_BUSY` until all acquired frames have been returned.

The queue has three slots. A full queue rejects new frames rather than reusing
active storage. Each slot holds at most 32 MiB of packed pixels, allocated on
demand. Dimensions are limited to 4096 on each axis, source stride to 65536
bytes. This is a test transport, not the Darwin IOSurface API.
