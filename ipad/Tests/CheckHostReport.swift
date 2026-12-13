import Foundation

@main
enum CheckHostReport {
    static func main() {
        let report = HostReport.collect()
        precondition(!report.osVersion.isEmpty)
        precondition(report.description.contains("Guest runtime: not connected"))
        precondition(report.description.contains(report.architecture))
        precondition(report.description.contains(report.graphics.summary))
        precondition(HostReport.Graphics.failed("Test failure").summary == "Test failure")
        #if !canImport(Metal)
        precondition(report.graphics == .unavailable)
        #endif
        print(report.description)
    }
}
