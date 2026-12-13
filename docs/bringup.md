# From a scheduled fixture to a macOS desktop

The goal is a **local guest user session**: Apple's macOS processes draw their own desktop and respond to input inside one iPad app. This is not a kernel boot. A simulated UI, a remote Mac, individually ported apps or a successful CPU benchmark would not meet that goal.

[Architecture](architecture.md) describes the design. The gates below describe what a test must observe. **Only self-authored fixtures are in scope for this milestone.** Later gates are requirements, not results or a claim that stock iPadOS can meet them.

## Reproduce the baseline

From the repository root on a host with a C11 compiler:

```sh
make test
make demo
./build/macpad-smoke --trace
```

Require a zero exit code as well as the trace. In [the demo](../demo/mp_demo.c), task 2 tries to receive first. It must block, wake on task 1's send and receive the request. Task 1 must also block and wake for the reply. Expect two sends, two receives, two exits, no faults and a final summary with zero dropped events. The trace describes scheduling, **not** message bytes: the harness itself checks the peer, length and private receipts (`pong` for task 1, `ping` for task 2).

Keep this test small and deterministic. Add a separate test for each subsequent gate; never change the fixture's definition of success to stand for a later milestone. For every test set an instruction or event budget and a host timeout. A stalled guest, unimplemented operation or incomplete trace is not a pass. Record the first failing guest task, image-relative PC, operation and reason; do not silently return success for missing services.

## Next gates, in dependency order

### 1. Guest code uses its own memory

The original mailbox trace still uses the contiguous interpreter path to keep its protocol test independent. The second smoke check uses the mapped interpreter and explicit RX and RW regions. It runs two synthetic programs at identical guest addresses with private stacks and a nested call that spans scheduler yields. Separate faulting tasks attempt a store across a writable/read-only region boundary, an unmapped instruction fetch, and a service read spanning the end of its stack. The test checks that neither side of the invalid write changes and that the healthy tasks still exit with their own results.

Run `make test` or the iPad **Run guest self-test** to exercise both paths. The region model is deliberately small and does not model the macOS VM subsystem. Before relying on it for normal process startup, add the necessary thread-local state and initial stack/argument layout; keep all guest addresses separate from host pointers.

### 2. Real executable startup and dynamic linking

The [fixture reader](../loader/README.md) accepts a narrow two-segment format. Keep that contract separate. For a selected macOS build, model the [loader's](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/mach_loader.c) segment mappings, zero-fill, protections, stack and handoff to [dyld](https://github.com/apple-oss-distributions/dyld/blob/main/dyld/dyldMain.cpp). Dynamic startup is not a jump straight to `LC_MAIN`. Support the guest's calling convention, thread state, required instructions and error returns; reject unsupported CPU subtypes explicitly.

**Prove it in two steps:**

1. Run a normally linked, self-authored ARM64 executable with a private dylib. Verify argument passing, a constructor running exactly once, a resolved external call and the expected exit value. Remove the dylib and require a named load failure.
2. Separately show that the selected guest's actual dyld loads a system dependency from its matching shared cache. Check subcache identities, mappings, slide and required fixups. Reject a missing or mismatched subcache before execution. Host libraries or a canned symbol table do not count.

### 3. Darwin services and real init

Replace the synthetic register protocol at the guest ABI boundary. Model [Mach messages](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/message.h), task-local port names, transferable rights, descriptor lifetimes, replies and timeouts. Implement the virtual files, descriptors, clocks, waits, threads and process lifecycle needed by the selected guest. A guest process must remain a virtual task, not a request to spawn an iPadOS process.

**Prove it:** start the guest's own [launchd](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html) as guest PID 1. Trace its image identity and two jobs it starts. One job registers a service; the other looks it up and receives a verifiable reply. Terminate the service, check resource cleanup and a bounded failure for a stale right, then verify relaunch under the job's declared policy. Hard-coded launch order in the host does not qualify.

### 4. Guest pixels and input

First present a guest-written test pattern with padded rows through a bounded buffer queue to a [Metal drawable](https://developer.apple.com/documentation/metal/mtlcommandbuffer/present%28_%3A%29). Verify corners, format, stride and frame IDs through resize and delayed GPU completion. Do not recycle an in-flight buffer. A host texture clear tests a different path.

Then implement the display and surface-sharing contracts the selected guest requires. Trace a frame from **guest WindowServer** to presentation. Send pointer and keyboard events through the guest input path and observe the guest login UI update. Verify a full redraw after occlusion and resume, without moving the pointer. [iDroid's Android architecture](https://github.com/tiann/iDroid/blob/main/docs/architecture.md) is a comparison, not evidence that its process or GPU backend works on iPadOS.

### 5. Physical iPad acceptance

Use the [iPad checklist](../ipad/README.md) for the host probe and fixture first. Record host OS, hardware model, commit, build configuration, guest build, execution backend and resolution. An unsigned build or simulator result is not a device run.

On a physical iPad, demonstrate guest login, Finder and Dock as distinct guest processes. Launch Terminal from Finder, run `printf 'MacPad %d\n' 42` and verify the output line, switch windows, close Terminal, background and resume, then reopen it. Check cancellation and a clean second session without leaked tasks or surfaces. Repeat cold and warm runs using the [measurement protocol](architecture.md#performance-and-provenance); record failures and peak memory alongside timings.

Keep the interpreter as the reference. Use JIT only where already permitted; otherwise mark it **not tested**. Compare instruction-boundary state, faults and outputs before timing. Byte emission alone is not JIT execution. Use only trusted fixtures and guest software you have permission to use. Keep guest images, caches, credentials and personal traces out of the repository and CI artifacts.
