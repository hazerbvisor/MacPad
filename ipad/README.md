# MacPad host diagnostics for iPad

Open **MacPad.xcodeproj** in Xcode, select the **MacPad** scheme and an iPad simulator, then run. The app uses SwiftUI and Metal from the iOS SDK (deployment target 17.0, iPad only). No generator, third-party dependency, special entitlement, or firmware is required. For a physical iPad, select your development team and an available bundle ID in Signing & Capabilities. The project contains neither a signing team nor signing credentials.

Simulator compile check on a Mac with Xcode and the iOS SDK:

```sh
cd ipad
xcodebuild -project MacPad.xcodeproj -scheme MacPad \
    -configuration Debug -destination 'generic/platform=iOS Simulator' \
    CODE_SIGNING_ALLOWED=NO build
```

## What this checks

**Check host** reads the host CPU architecture and OS version, allocates one shared RGBA texture, clears it to magenta on the GPU, and verifies its bytes on the CPU. The operation runs off the UI thread. If the test fails, the last report explains which stage failed. **Share diagnostic report** sends nothing unless you choose a share destination.

This is an independent host probe. It does not link or run the guest runtime. A green result says nothing about guest display compatibility, JIT availability, memory limits, Finder, or macOS boot. No special device setup is required. GPU results on a simulator describe the simulator, not an iPad.

## Device verification checklist

1. Launch on an iPad in landscape, rotate to portrait, and narrow the window. The report should remain readable at accessibility text sizes.
2. Tap **Check host**. On a physical M4 iPad, expect ARM64 and either **Pixel verified** or a specific diagnostic. Repeat after backgrounding. Check that the controls remain responsive.
3. Share the report into a private note if desired and verify it contains no device identifier or file paths. Check the guest status remains **Not connected**.

## Later: compare the actual runtimes

Only after a guest runner is linked and a JIT is legitimately available, run the same trusted ARM64 workload in interpreter and JIT modes on the same iPad. Record device, OS, build revision, compiler flags, starting thermal state and power mode. Separate translation/cold launch from warm execution. Verify matching message content and final memory checksums first. Alternate modes, report the median and p95 over at least 30 warm runs, and keep failures visible. For a Henge comparison use the same guest workload and output, not guest boot time against the single-pixel probe. Measure time to a working login screen separately once that milestone exists.
