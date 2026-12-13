/// A result from the in-process synthetic fixture, not a macOS boot status.
enum GuestCheck: Equatable, Sendable {
    case notRun
    case running
    case passed
    case failed(CInt)

    init(exitCode: CInt) {
        self = exitCode == 0 ? .passed : .failed(exitCode)
    }

    static func run() -> Self {
        Self(exitCode: mp_guest_smoke())
    }

    var summary: String {
        switch self {
        case .notRun: return "Not run"
        case .running: return "Running…"
        case .passed: return "Passed · ping → pong"
        case let .failed(code): return "Failed (code \(code))"
        }
    }
}
