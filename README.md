# MacPad

MacPad is an experimental iDroid-style compatibility runtime for running the real macOS desktop locally on stock iPadOS. It is not a Mac virtual machine or a port of individual Mac apps. The long-term design is a user-mode ARM64 translator and a replacement for the guest's kernel services, with host Metal presentation.

**Current milestone: synthetic guest loader and linked ARM64 test app, not a macOS boot.** The runtime runs two self-authored ARM64 fixtures through an interpreter and a cooperative scheduler. The receiver blocks on an empty mailbox, wakes for a bounded message, replies, and both tasks exit. A separate check runs two programs at the same virtual addresses with private stacks, survives a yield inside a nested call, and verifies that invalid memory and service arguments fault without affecting healthy peers. These fixtures use a toy protocol, not Darwin's process or Mach ABI. A separate test links an original executable and private library with LLVM, maps them into the interpreter, applies classic rebases/binds or a checked subset of modern chained fixups, and checks the actual result. An original guest stub validates its stack, calls the test library initializer, and enters the app without the host supplying the app registers.

```sh
make test
make demo
make trace     # deterministic JSON Lines event log
make test-linked  # classic fixups; Clang + LLVM LLD, no Apple SDK needed
make test-linked-chained  # same probe, modern chained fixups
make test-guest-launch  # original two-task startup fixture, not launchd
```

The iPad diagnostics project has a 2×2 pattern written by interpreted guest instructions and a separate guest-to-Metal drawable check. The latter verifies a texture readback, not the physical screen. The linked test app is a host harness, not a launcher for arbitrary Mac apps. CI also [compares translated arithmetic inside the linked test app](docs/jit-verification.md). The optional native JIT tests target authorized Apple Silicon Macs only and fail rather than silently falling back; the iPad app still uses the interpreter. This is not a WindowServer session or a benchmark against Henge.

See [the architecture notes](docs/architecture.md), [desktop bring-up gates](docs/bringup.md), and [the iPad project](ipad/). No Apple software is included. The prototype requires no jailbreak, entitlement changes, or platform protection changes.
