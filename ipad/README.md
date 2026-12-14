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
the structural issues and their mask. **Entry profile** separately reports
whether the file meets MacPad’s stricter [seven-segment layout](../entryproof/).
Five page starts can still accompany incompatible load commands or sections.
A layout match says nothing about the entry instruction, signature, source
build or cache. The inspector never reads code or pointer words and even a
matching fixture says **not admitted for execution**. Canceling clears the
old report.

## Run the checks

- **Run guest self-test** calls the shared C fixtures via the Swift bridging header. **Passed · mailbox and guest memory** means the synthetic ping/pong exchange completed and the private-stack and fault-isolation checks passed. A 2×2 color grid shows the pixel bytes written by interpreted guest instructions. Codes 101–107 identify private-memory fixture failures, 108–112 cover two guest threads sharing memory but retaining distinct thread data across a yield and return, and 201 identifies a failed pixel probe. The button is disabled during the check; tap **Run guest again** to repeat it. This is not a macOS boot or an iPad JIT check.
- **Check host** reads the CPU architecture and OS version, allocates a shared RGBA texture, clears it to magenta on the GPU, and verifies its bytes on the CPU. Failures show a specific diagnostic. **Share host report** shares only the host check, and only when you choose a destination.

- **Check guest display** runs a separate interpreted ARM64 producer through the [guest display port](../guestdisplay/). Its first publication is deliberately invalidated. It must query again and redraw both rows from one synthetic input packet. The host checks the 2×2 RGBA result and expands it to a 64×64 BGRA buffer with a 256-byte row stride. An on-demand [MTKView](https://developer.apple.com/documentation/metalkit/mtkview) blits it to the drawable and back, then [requests presentation](https://developer.apple.com/documentation/metal/mtlcommandbuffer/present(_:)). **Texture verified** requires successful GPU completion and byte-for-byte readback. It does not prove that pixels reached the physical screen.

The host check and guest self-test run independently off the UI thread. The display check runs a bounded 39-instruction fixture on demand and never blocks waiting for GPU completion. Each submission owns separate buffers. No guest storage is borrowed by the GPU. A pass does not demonstrate a desktop, real input delivery, JIT, Finder, or macOS boot. Simulator GPU results do not describe iPad hardware.

## Build and test

From the repository root with a C compiler, Swift and Python 3 installed:

```sh
sh ipad/check.sh
```

This portable check also runs in the Linux smoke job, independently of the macOS runner queue. It parses the UI source, runs host-report tests, and compiles and runs the Swift-to-C guest check twice, checking every BGRA upload pixel in both orientations of the top row. It also checks ARM64 and ARM64e metadata through the same Swift-to-C loader reader using original metadata only, including thin and universal wrappers with zeroed payloads, entry-layout mismatches, symlinks, directories and incomplete files. It does not build SwiftUI, run the Files picker or drawable check, or exercise a physical device. To compile the app on a Mac with Xcode and the iOS SDK:

```sh
xcodebuild -project ipad/MacPad.xcodeproj -scheme MacPad \
    -configuration Debug -destination 'generic/platform=iOS Simulator' \
    CODE_SIGNING_ALLOWED=NO build
```

## Verify on a physical iPad

Build the commit you want to verify via **Product → Run** on the paired iPad.
Record `git rev-parse HEAD`; keep source changes out of the test build except
local signing settings. After installation, stop debugging and reopen
**MacPad** from the iPad Home Screen. This checks a standalone launch, not a
simulator or a hosted Xcode build.

1. Tap **Check host**. Record its environment, system and Metal result.
2. Tap **Run guest self-test**, then **Check guest display**. Look at the
   screen: the tiles should show red and green over blue and white. Tap
   **Redraw guest display**; only the two top colors should swap. Record
   the reported **Drawable** result and what you actually saw.
3. Confirm **macOS boot → Session** still reads **Not started**. Tapping a
   diagnostic button runs a built-in fixture. It does not send that touch to
   the synthetic guest or to macOS.

Record or share only this short result. **Share host report** just covers the
host check. Omit serial numbers, UDIDs, accounts, signing profiles, file paths,
system files and full device logs.

```text
Commit: <full Git SHA>; configuration: <Debug or Release>
Device: <model>; iPadOS: <version/build>; launch: Home Screen
Host/Metal: <environment and result>
Synthetic guest/display: <result, drawable status, observed colors>
Physical input delivered to guest: not available in this build
Fresh local macOS session: not started in this build
```

**What would prove a boot later?** In a signed build that supports a real
session, cold-launch the physical iPad app with networking off once the
authorized local guest is ready. Record a sanitized startup trace showing the
trusted guest build and its own `launchd`, `WindowServer` and desktop starting
in the same session. Type a short throwaway value chosen on the spot into a
guest app and verify its response on screen. Tie the guest input receipt and
resulting frame to that session without logging the text or guest data.
Simulator passes, loader metadata, host touches, texture readback and
pre-rendered screens are not that evidence.

## Later: compare the actual runtimes

Only after a JIT is legitimately available, run the same trusted ARM64 workload in interpreter and JIT modes on the same iPad. Record device, OS, build revision, compiler flags, starting thermal state and power mode. Separate translation/cold launch from warm execution. Verify matching message content and final memory checksums first. Alternate modes, report the median and p95 over at least 30 warm runs, and keep failures visible. For a Henge comparison use the same guest workload and output, not guest boot time against the single-pixel probe. Measure time to a working login screen separately once that milestone exists.
