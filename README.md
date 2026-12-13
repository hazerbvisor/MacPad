# MacPad

MacPad is an experimental iDroid-style compatibility runtime for running the real macOS desktop locally on stock iPadOS. It is not a Mac virtual machine or a port of individual Mac apps. The long-term design is a user-mode ARM64 translator and a replacement for the guest's kernel services, with host Metal presentation.

**Current milestone: isolated guest stacks, not a macOS boot.** The runtime runs two self-authored ARM64 fixtures through an interpreter and a cooperative scheduler. The receiver blocks on an empty mailbox, wakes for a bounded message, replies, and both tasks exit. A separate check runs two programs at the same virtual addresses with private stacks, survives a yield inside a nested call, and verifies that invalid memory and service arguments fault without affecting healthy peers. These fixtures use a toy protocol, not Darwin's process or Mach ABI.

```sh
make test
make demo
make trace     # deterministic JSON Lines event log
```

The iPad diagnostics project can build the same guest self-test separately from the host Metal check. This is not an iPad JIT, a WindowServer session, or a benchmark against Henge.

See [the architecture notes](docs/architecture.md), [desktop bring-up gates](docs/bringup.md), and [the iPad project](ipad/). No Apple software is included. The prototype requires no jailbreak, entitlement changes, or platform protection changes.
