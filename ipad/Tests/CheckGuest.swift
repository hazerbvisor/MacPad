@main
enum CheckGuest {
    static func main() {
        precondition(GuestCheck.notRun.summary == "Not run")
        precondition(GuestCheck.running != .passed)
        precondition(GuestCheck(exitCode: 0) == .passed)
        precondition(GuestCheck(exitCode: 1) == .failed(1))
        precondition(GuestCheck(exitCode: -3).summary == "Failed (code -3)")

        // Exercise the actual Swift -> C entry point twice, as when tapping Run again.
        for _ in 0..<2 {
            let result = GuestCheck.run()
            precondition(result == .passed, result.summary)
            precondition(GuestPixels.run() == [
                255, 0, 0, 255, 0, 255, 0, 255,
                0, 0, 255, 255, 255, 255, 255, 255
            ])
            print("Synthetic guest: \(result.summary); pixel readback passed")
        }
    }
}
