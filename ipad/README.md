# MacPad diagnostics for iPad

Open **MacPad.xcodeproj** in Xcode, select the **MacPad** scheme and an iPad simulator, then run. Keep the rest of the repository beside this directory: the app compiles the same C sources as the command-line demo. The target uses SwiftUI and Metal from the iOS SDK (iPad only, deployment target 17.0). No generator, third-party dependency, special entitlement, or firmware is required. For a physical iPad, select your development team and an available bundle ID in Signing & Capabilities. The project contains neither a signing team nor signing credentials.

## Run the checks

- **Run guest self-test** calls the shared C fixtures via the Swift bridging header. **Passed · mailbox and guest memory** means the synthetic ping/pong exchange completed and the private-stack and fault-isolation checks passed. A 2×2 color grid shows the pixel bytes written by interpreted guest instructions. Codes 101–107 identify guest-memory fixture failures, and code 201 identifies a failed pixel probe. The button is disabled during the check; tap **Run guest again** to repeat it. This is not a macOS boot or an iPad JIT check.
- **Check host** reads the CPU architecture and OS version, allocates a shared RGBA texture, clears it to magenta on the GPU, and verifies its bytes on the CPU. Failures show a specific diagnostic. **Share host report** shares only the host check, and only when you choose a destination.

Both checks run off the UI thread and are independent. A Metal pass does not prove that the guest runs, and a guest pass does not demonstrate a desktop, JIT, Finder, or macOS boot. Simulator GPU results do not describe iPad hardware.

## Build and test

From the repository root with a C compiler and Swift installed:

```sh
sh ipad/check.sh
```

This parses the UI source, runs host-report tests, and compiles and runs the Swift-to-C guest check twice. It does not build SwiftUI or exercise a physical device. To compile the app on a Mac with Xcode and the iOS SDK:

```sh
xcodebuild -project ipad/MacPad.xcodeproj -scheme MacPad \
    -configuration Debug -destination 'generic/platform=iOS Simulator' \
    CODE_SIGNING_ALLOWED=NO build
```

## Device verification checklist

1. Launch in landscape, rotate to portrait, and narrow the window. The report should remain readable at accessibility text sizes.
2. Before running anything, confirm the guest result is **Not run**. Tap **Check host**. The guest result must not change. On a physical M4 iPad, expect ARM64 and either **Pixel verified** or a specific diagnostic.
3. Tap **Run guest self-test**, then **Run guest again**. Observe a fresh result each time and confirm the host report stays unchanged. Repeat after backgrounding. Verify that no macOS boot or JIT capability is reported.
4. Share the host report into a private note if desired and verify it contains no device identifier or file paths.

## Later: compare the actual runtimes

Only after a JIT is legitimately available, run the same trusted ARM64 workload in interpreter and JIT modes on the same iPad. Record device, OS, build revision, compiler flags, starting thermal state and power mode. Separate translation/cold launch from warm execution. Verify matching message content and final memory checksums first. Alternate modes, report the median and p95 over at least 30 warm runs, and keep failures visible. For a Henge comparison use the same guest workload and output, not guest boot time against the single-pixel probe. Measure time to a working login screen separately once that milestone exists.
