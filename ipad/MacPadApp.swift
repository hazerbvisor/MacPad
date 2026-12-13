import SwiftUI

@main
struct MacPadApp: App {
    var body: some Scene {
        WindowGroup {
            HostDiagnostics()
        }
    }
}

private struct HostDiagnostics: View {
    @State private var report: HostReport?
    @State private var running = false

    var body: some View {
        NavigationStack {
            Form {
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
                            Label("Share diagnostic report", systemImage: "square.and.arrow.up")
                        }
                    }
                }

                Section("macOS guest") {
                    Text("Not connected")
                        .font(.headline)
                    Text("This app does not boot macOS. The first runtime test runs separately and checks whether two guest tasks can exchange messages. Host diagnostics don’t test the guest, JIT or desktop graphics.")
                        .foregroundStyle(.secondary)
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
