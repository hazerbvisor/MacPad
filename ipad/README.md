# MacPad diagnostics for iPad

Open **MacPad.xcodeproj** in Xcode, select the **MacPad** scheme and an iPad simulator, then run. Keep the rest of the repository beside this directory: the app compiles the same C sources as the command-line demo. The target uses SwiftUI and Metal from the iOS SDK (iPad only, deployment target 17.0). No generator, third-party dependency, special entitlement, or firmware is required. The project contains neither a signing team nor signing credentials.

For a stock iPad, [pair it with Xcode](https://developer.apple.com/documentation/xcode/running-your-app-on-simulated-or-physical-devices), choose your development team and a unique bundle ID in **Signing & Capabilities**, and select the paired iPad as the run destination. Enable [Developer Mode](https://developer.apple.com/documentation/xcode/enabling-developer-mode-on-a-device/) when prompted for a development build, then use **Product → Run**. The unsigned CI build cannot be installed as-is. Signing this diagnostics app does not grant JIT access.

**macOS boot → Session** stays **Not started** even if every diagnostic passes. The adjacent loader status is a file inspection result, not an attempted boot. This build does not match a shared cache or launch an operating system.

## Inspect a local loader (optional)

**Inspect dyld in Files** reads a single standalone Mach-O file you already have
permission to inspect, not a disk image, installer, archive, shared cache or
guest folder. Choose an already-downloaded file; an external Files provider
may fetch its own copy before allowing a read. MacPad uses a temporary
[Files grant](https://developer.apple.com/documentation/swiftui/view/fileimporter(ispresented:allowedcontenttypes:oncompletion:))
and [coordinates the read](https://developer.apple.com/documentation/foundation/nsfilecoordinator)
off the main actor. It does not keep a bookmark, copy the file into the app,
execute it, upload it or include the result in **Share host report**.

The [metadata reader](../bootloader/) reads at most 64 KiB across slices.
The result shows each ARM64-family slice's declared UUID, subtype, entry
file offset when known, segment count, pointer formats and fixture-mapper
blockers. For subtype `0x80000002`, it also shows format-12 page starts or
the structural issues and their mask. This independent layout check neither
overrides the fixture mapper nor verifies a signature or build. Even an original fixture with no layout
issues says **not admitted for execution**. Canceling clears the old report.

## Run the checks

- **Run guest self-test** calls the shared C fixtures via the Swift bridging header. **Passed · mailbox and guest memory** means the synthetic ping/pong exchange completed and the private-stack and fault-isolation checks passed. A 2×2 color grid shows the pixel bytes written by interpreted guest instructions. Codes 101–107 identify private-memory fixture failures, 108–112 cover two guest threads sharing memory but retaining distinct thread data across a yield and return, and 201 identifies a failed pixel probe. The button is disabled during the check; tap **Run guest again** to repeat it. This is not a macOS boot or an iPad JIT check.
- **Check host** reads the CPU architecture and OS version, allocates a shared RGBA texture, clears it to magenta on the GPU, and verifies its bytes on the CPU. Failures show a specific diagnostic. **Share host report** shares only the host check, and only when you choose a destination.

- **Check guest display** runs a separate interpreted ARM64 producer through the [guest display port](../guestdisplay/). Its first publication is deliberately invalidated. It must query again and redraw both rows from one synthetic input packet. The host checks the 2×2 RGBA result and expands it to a 64×64 BGRA buffer with a 256-byte row stride. An on-demand [MTKView](https://developer.apple.com/documentation/metalkit/mtkview) blits it to the drawable and back, then [requests presentation](https://developer.apple.com/documentation/metal/mtlcommandbuffer/present(_:)). **Texture verified** requires successful GPU completion and byte-for-byte readback. It does not prove that pixels reached the physical screen.

The host check and guest self-test run independently off the UI thread. The display check runs a bounded 39-instruction fixture on demand and never blocks waiting for GPU completion. Each submission owns separate buffers. No guest storage is borrowed by the GPU. A pass does not demonstrate a desktop, real input delivery, JIT, Finder, or macOS boot. Simulator GPU results do not describe iPad hardware.

## Build and test

From the repository root with a C compiler and Swift installed:

```sh
sh ipad/check.sh
```

This portable check also runs in the Linux smoke job, independently of the macOS runner queue. It parses the UI source, runs host-report tests, and compiles and runs the Swift-to-C guest check twice, checking every BGRA upload pixel in both orientations of the top row. It also checks ARM64 and ARM64e metadata through the same Swift-to-C loader reader using original headers only, including rejection of symlinks, directories and incomplete files. It does not build SwiftUI, run the Files picker or drawable check, or exercise a physical device. To compile the app on a Mac with Xcode and the iOS SDK:

```sh
xcodebuild -project ipad/MacPad.xcodeproj -scheme MacPad \
    -configuration Debug -destination 'generic/platform=iOS Simulator' \
    CODE_SIGNING_ALLOWED=NO build
```

## Device verification checklist

1. Record the tested commit, iPad model and OS version without a device identifier. Launch in landscape, rotate to portrait, and narrow the window. The report should remain readable at accessibility text sizes.
2. Before running anything, confirm the guest result is **Not run**. Tap **Check host**. The guest result must not change. On a physical M4 iPad, expect ARM64 and either **Pixel verified** or a specific diagnostic.
3. Tap **Run guest self-test**, then **Run guest again**. Observe a fresh result each time and confirm the host report stays unchanged. Repeat after backgrounding. Verify that no macOS boot or JIT capability is reported.
4. Share the host report into a private note if desired and verify it contains no device identifier or file paths.
5. Tap **Check guest display** and inspect all four corners: red and green above blue and white. Expect **Texture verified**. Tap **Redraw guest display**: only red and green should trade places. Rotate, then background and resume without tapping. Check that the latest pattern returns and no delayed result replaces it. Test with Metal API validation enabled. Record device and OS separately from simulator results.
6. Optionally choose **Inspect dyld in Files** and select an authorized local loader file. Confirm that only metadata or an error appears, then cancel a second selection and check that no previous result remains. A regular text file must show an error. Confirm the loader status follows the inspection and **Session** is still **Not started**. This inspection is independent of all synthetic checks.

## Later: compare the actual runtimes

Only after a JIT is legitimately available, run the same trusted ARM64 workload in interpreter and JIT modes on the same iPad. Record device, OS, build revision, compiler flags, starting thermal state and power mode. Separate translation/cold launch from warm execution. Verify matching message content and final memory checksums first. Alternate modes, report the median and p95 over at least 30 warm runs, and keep failures visible. For a Henge comparison use the same guest workload and output, not guest boot time against the single-pixel probe. Measure time to a working login screen separately once that milestone exists.
