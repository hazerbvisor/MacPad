@main
enum CheckGuest {
    static func main() {
        precondition(GuestCheck.notRun.summary == "Not run")
        precondition(GuestCheck.running != .passed)
        precondition(GuestCheck(exitCode: 0) == .passed)
        precondition(GuestCheck(exitCode: 1) == .failed(1))
        precondition(GuestCheck(exitCode: -3).summary == "Failed (code -3)")

        // Exercise the actual Swift -> C entry point twice, as when tapping Run again.
        for pass in 0..<2 {
            let result = GuestCheck.run()
            precondition(result == .passed, result.summary)
            precondition(GuestPixels.run() == [
                255, 0, 0, 255, 0, 255, 0, 255,
                0, 0, 255, 255, 255, 255, 255, 255
            ])
            var upload = [UInt8](repeating: 0, count: Int(MP_IPAD_BYTES))
            let ok = upload.withUnsafeMutableBufferPointer {
                mp_ipad_display_probe(CInt(pass), $0.baseAddress, $0.count)
            }
            precondition(ok == 1)
            // BGRA, not RGBA. Only the top two tiles swap on the second run.
            let tiles: [[UInt8]] = [[0, 0, 255, 255], [0, 255, 0, 255],
                                    [255, 0, 0, 255], [255, 255, 255, 255]]
            precondition(upload.count == 64 * 64 * 4)
            for y in 0..<64 {
                for x in 0..<64 {
                    let index = y < 32 ? ((x / 32) ^ pass) : 2 + (x / 32)
                    let offset = (y * 64 + x) * 4
                    precondition(upload[offset..<(offset + 4)].elementsEqual(tiles[index]))
                }
            }
            print("Synthetic guest: \(result.summary); pixel readback and BGRA staging passed")
        }
    }
}
