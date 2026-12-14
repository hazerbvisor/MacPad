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

The original mailbox trace still uses the contiguous interpreter path to keep its protocol test independent. The second smoke check uses the mapped interpreter and explicit RX and RW regions. It runs two synthetic programs at identical guest addresses with private stacks, a nested call spanning scheduler yields, and distinct guest thread-pointer values across a service call. Separate faulting tasks attempt a store across a writable/read-only region boundary, an unmapped instruction fetch, and a service read spanning the end of its stack. The test checks that neither side of the invalid write changes and that the healthy tasks still exit with their own results.

Run `make test` or the iPad **Run guest self-test** to exercise both paths. A second run within the memory check schedules two threads in **one** guest address space. Each stores its own 64-bit value via TPIDRRO_EL0, clears the working registers, yields inside a call and reloads the correct slot after both threads have run. Check the updated slots, restored stacks and return values. These slots are distinct, not protected from other threads sharing the same memory.

The region model is deliberately small and does not model the macOS VM subsystem. The linked probe below adds an original test program’s initial argument frame, and the interpreter keeps a virtual thread-pointer register per CPU. Real Darwin TLS layout and thread startup remain unimplemented. Guest addresses remain separate from host pointers.

### 2. Real executable startup and dynamic linking

The original [fixture reader](../loader/README.md) stays separate. `make test-linked` compiles and links an original SDK-free ARM64 Mach-O executable and its private dylib. The host harness maps both images, applies classic pointer rebases and eager binds, seals read-only data, builds the guest argument frame, and checks that an external call returns 42 only with correct arguments and exactly one initializer run. It also checks a missing dependency by install name. A second LLVM-linked pair passes through checked chained binds and rebases, with a read-only initializer offset table. These are both self-authored probes; neither runs Apple’s loader. [Fixture source and build requirements](../fixtures/dynamic/README.md).

The [linked translation checks](jit-verification.md#linked-guest-two-different-tests) use this same pair. Hosted replay links translated arithmetic ahead of time. A separate local test requires live JIT on an already authorized Apple silicon Mac. Neither result advances the guest loader beyond this probe.

The harness still performs bounded fixups in the host, but the positive startup path now enters an original synthetic guest loader: it validates its SP frame, calls the initializer and tail-branches to LC_MAIN with arguments it read from guest memory. It does **not** run Apple's dyld. [Synthetic handoff and limitations](synthetic-dylinker-gate.md). The next loader proof is a handoff to one authorized guest build's actual dyld at its own entry, not another direct LC_MAIN call. Match the build's cache UUID and CPU subtype; characterize chained fixups, TLS and required guest services without importing Apple binaries into the repository. Resolve one system dependency, and require an explicit failure for a missing or mismatched cache. The [mapped loader-entry test](../tests/loaderentry/README.md) already enters a second, original loader using its `LC_UNIXTHREAD` guest address. Cache metadata checks also validate an original in-cache loader's identity and RX entry numerically. Neither loads a system shared cache or executes Apple code.

### 3. Darwin services and real init

`make test-guest-launch` runs the original two-task startup fixture that reads a private in-memory configuration, discovers a named service, delivers one byte and wakes the receiving task. The receiver turns that byte into a checked RGBA pixel through its guest surface. An unknown name faults the requesting fixture without presenting a frame, and the port is revoked when either task exits or faults. The read-only guest configuration call is reusable and validates borrowed path bytes and the entire destination before copying. Its [offline translation replay](../tests/guestlaunch/replay.md) also compares mapped CPU and memory across service boundaries. This fixture uses custom service numbers and cannot start `launchd`; it tests the boundaries that a future Darwin compatibility layer will need.

Replace the synthetic register protocol at the guest ABI boundary. Model [Mach messages](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/message.h), task-local port names, transferable rights, descriptor lifetimes, replies and timeouts. Implement the virtual files, descriptors, clocks, waits, threads and process lifecycle needed by the selected guest. A guest process must remain a virtual task, not a request to spawn an iPadOS process.

**Prove it:** start the guest's own [launchd](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html) as guest PID 1. Trace its image identity and two jobs it starts. One job registers a service; the other looks it up and receives a verifiable reply. Terminate the service, check resource cleanup and a bounded failure for a stale right, then verify relaunch under the job's declared policy. Hard-coded launch order in the host does not qualify.

### 4. Guest pixels and input

First present a guest-written test pattern with padded rows through a bounded buffer queue to a [Metal drawable](https://developer.apple.com/documentation/metal/mtlcommandbuffer/present%28_%3A%29). Verify corners, format, stride and frame IDs through resize and delayed GPU completion. Do not recycle an in-flight buffer. A host texture clear tests a different path.

Then implement the display and surface-sharing contracts the selected guest requires. Trace a frame from **guest WindowServer** to presentation. Send pointer and keyboard events through the guest input path and observe the guest login UI update. Verify a full redraw after occlusion and resume, without moving the pointer. [iDroid's Android architecture](https://github.com/tiann/iDroid/blob/main/docs/architecture.md) is a comparison, not evidence that its process or GPU backend works on iPadOS.

### 5. Physical iPad acceptance

Use the [iPad checklist](../ipad/README.md) for the host probe and fixture first. Record host OS, hardware model, commit, build configuration, guest build, execution backend and resolution. An unsigned build or simulator result is not a device run.

On a physical iPad, demonstrate guest login, Finder and Dock as distinct guest processes. Launch Terminal from Finder, run `printf 'MacPad %d\n' 42` and verify the output line, switch windows, close Terminal, background and resume, then reopen it. Check cancellation and a clean second session without leaked tasks or surfaces. Repeat cold and warm runs using the [measurement protocol](architecture.md#performance-and-provenance); record failures and peak memory alongside timings.

Keep the interpreter as the reference. Use JIT only where already permitted; otherwise mark it **not tested**. Compare instruction-boundary state, faults and outputs before timing. Byte emission alone is not JIT execution. Use only trusted fixtures and guest software you have permission to use. Keep Apple guest images, system caches, credentials and personal traces out of the repository and CI artifacts. Only the self-authored probe pair and its arithmetic capture are transferred between the linked-test jobs.

The diagnostic app can show a 2×2 pixel grid produced by guest ARM64 stores and copied through the surface queue. This verifies guest-to-host pixel transfer, not a Metal drawable driven by the guest or a WindowServer session.
