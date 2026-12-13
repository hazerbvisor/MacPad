# MacPad

MacPad is an experimental iDroid-style compatibility runtime for running the real macOS desktop locally on stock iPadOS. It is not a Mac virtual machine or a port of individual Mac apps. The long-term design is a user-mode ARM64 translator and a replacement for the guest's kernel services, with host Metal presentation.

**Milestone 0 is a host-side smoke test, not a macOS boot or a working iPad JIT.** The runtime executes two self-authored ARM64 test programs with a checked, deliberately small interpreter. Each program enters a synthetic syscall; the harness mediates a bounded local request and reply between them. It does not load Apple executables, import a macOS image, run Apple's launchd, or front a real desktop.

```sh
make test
make demo
```

The iPad shell is a separate host/Metal diagnostic, not connected to the guest engine. Hardware results and any speedup over Henge remain unmeasured.

See [the architecture notes](docs/architecture.md) and [the iPad project](ipad/). No Apple software is included. The prototype requires no jailbreak, entitlement changes, or platform protection changes.
