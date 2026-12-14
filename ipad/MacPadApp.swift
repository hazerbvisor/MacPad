import SwiftUI
import UniformTypeIdentifiers

@main
struct MacPadApp: App {
    var body: some Scene {
        WindowGroup {
            Diagnostics()
        }
    }
}

private struct Diagnostics: View {
    @State private var report: HostReport?
    @State private var running = false

    var body: some View {
        NavigationStack {
            Form {
                LoaderDiagnostics()
                GuestDiagnostics()
                GuestDisplayCheck()

                Section {
                    Label("Host diagnostics", systemImage: "ipad")
                        .font(.title2.weight(.semibold))
                    Text("Check this device’s CPU architecture and verify that Metal can render a pixel and read it back.")
                        .foregroundStyle(.secondary)
                    Button {
                        runProbe()
                    } label: {
                        if running {
                            ProgressView("Checking host…")
                        } else {
                            Label(report == nil ? "Check host" : "Check again",
                                  systemImage: "play.fill")
                        }
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(running)
                }

                if let report {
                    Section("Last host check") {
                        LabeledContent("Environment", value: report.environment)
                        LabeledContent("System", value: report.osVersion)
                        LabeledContent("CPU", value: report.architecture)
                        LabeledContent("Metal readback", value: report.graphics.summary)
                        ShareLink(item: report.description) {
                            Label("Share host report", systemImage: "square.and.arrow.up")
                        }
                    }
                }
            }
            .navigationTitle("MacPad")
        }
    }

    @MainActor
    private func runProbe() {
        guard !running else { return }
        running = true
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                HostReport.collect()
            }.value
            report = result
            running = false
        }
    }
}

private struct LoaderDiagnostics: View {
    @State private var choosing = false
    @State private var inspecting = false
    @State private var result: LoaderInspection?

    var body: some View {
        Section {
            Label("macOS boot", systemImage: "desktopcomputer")
                .font(.title2.weight(.semibold))
            LabeledContent("Session", value: "Not started")
            LabeledContent("Loader", value: inspecting ? "Inspecting…" : result?.gate ?? "Not inspected")
            Text("This build can inspect a loader, but cannot start macOS. It does not verify a matching shared cache.")
                .foregroundStyle(.secondary)
        }

        Section {
            Label("Loader inspection", systemImage: "doc.text.magnifyingglass")
                .font(.title2.weight(.semibold))
            Button("Inspect dyld in Files") {
                result = nil
                choosing = true
            }
            .buttonStyle(.bordered)
            .disabled(inspecting || choosing)
            if inspecting {
                ProgressView("Reading metadata…")
            } else if let result {
                Text(verbatim: result.summary)
                    .textSelection(.enabled)
            }
        } footer: {
            Text("For a standalone dyld file you already have permission to read. This checks metadata locally. It does not install or boot macOS.")
        }
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.data]) { selection in
            Task { @MainActor in
                guard case let .success(url) = selection else {
                    result = .unreadable
                    return
                }
                inspecting = true
                result = await Task.detached(priority: .userInitiated) {
                    LoaderInspection.inspectSelection(url)
                }.value
                inspecting = false
            }
        }
    }
}

private struct GuestDiagnostics: View {
    @State private var check: GuestCheck = .notRun
    @State private var pixels: [UInt8]?

    var body: some View {
        Section {
            Label("Guest self-test", systemImage: "cpu")
                .font(.title2.weight(.semibold))
            Text("Run built-in ARM64 programs to check messages, isolated stacks, and pixel output.")
                .foregroundStyle(.secondary)
            Button {
                runGuest()
            } label: {
                if check == .running {
                    ProgressView("Running guest…")
                } else {
                    Label(check == .notRun ? "Run guest self-test" : "Run guest again",
                          systemImage: "play.fill")
                }
            }
            .buttonStyle(.borderedProminent)
            .disabled(check == .running)
            LabeledContent("Result", value: check.summary)
            if let pixels {
                LabeledContent("Guest pixels") {
                    VStack(spacing: 1) {
                        ForEach(0..<GuestPixels.height, id: \.self) { row in
                            HStack(spacing: 1) {
                                ForEach(0..<GuestPixels.width, id: \.self) { column in
                                    let offset = 4 * (row * GuestPixels.width + column)
                                    Rectangle()
                                        .fill(Color(red: Double(pixels[offset]) / 255,
                                                    green: Double(pixels[offset + 1]) / 255,
                                                    blue: Double(pixels[offset + 2]) / 255,
                                                    opacity: Double(pixels[offset + 3]) / 255))
                                        .frame(width: 14, height: 14)
                                }
                            }
                        }
                    }
                    .accessibilityLabel("Pixel grid from the interpreted guest")
                }
            }
        } footer: {
            Text("This is a synthetic test. It does not boot macOS or use JIT.")
        }
    }

    @MainActor
    private func runGuest() {
        guard check != .running else { return }
        check = .running
        pixels = nil
        Task {
            let result = await Task.detached(priority: .userInitiated) { () -> (GuestCheck, [UInt8]?) in
                let core = GuestCheck.run()
                guard core == .passed else { return (core, nil) }
                guard let output = GuestPixels.run() else { return (.failed(201), nil) }
                return (.passed, output)
            }.value
            check = result.0
            pixels = result.1
        }
    }
}
