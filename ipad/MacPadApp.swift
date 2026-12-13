import SwiftUI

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
                GuestDiagnostics()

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

private struct GuestDiagnostics: View {
    @State private var check: GuestCheck = .notRun

    var body: some View {
        Section {
            Label("Guest self-test", systemImage: "cpu")
                .font(.title2.weight(.semibold))
            Text("Run two built-in ARM64 test programs in the interpreter and check that they exchange a message and exit.")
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
        } footer: {
            Text("This is a synthetic test. It does not boot macOS or use JIT.")
        }
    }

    @MainActor
    private func runGuest() {
        guard check != .running else { return }
        check = .running
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                GuestCheck.run()
            }.value
            check = result
        }
    }
}
