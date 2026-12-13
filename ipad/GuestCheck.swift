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

/// Pixels come from interpreted ARM64 stores, not from the host Metal test.
enum GuestPixels {
    static let width = Int(MP_SURFACE_PROBE_WIDTH)
    static let height = Int(MP_SURFACE_PROBE_HEIGHT)

    static func run() -> [UInt8]? {
        var pixels = [UInt8](repeating: 0, count: Int(MP_SURFACE_PROBE_BYTES))
        let success = pixels.withUnsafeMutableBufferPointer {
            mp_surface_probe_rgba($0.baseAddress, $0.count)
        }
        return success == 1 ? pixels : nil
    }
}
