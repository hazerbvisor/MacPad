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
        let mailbox = mp_guest_smoke()
        guard mailbox == 0 else { return Self(exitCode: mailbox) }
        let memory = mp_guest_memory_smoke()
        return Self(exitCode: memory == 0 ? 0 : memory + 100)
    }

    var summary: String {
        switch self {
        case .notRun: return "Not run"
        case .running: return "Running…"
        case .passed: return "Passed · mailbox and guest memory"
        case let .failed(code): return "Failed (code \(code))"
        }
    }
}
