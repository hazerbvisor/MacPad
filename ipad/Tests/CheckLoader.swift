import Foundation

@main
enum CheckLoader {
    /// Header and UUID only. No executable bytes or system files.
    static func header(subtype: UInt32) -> Data {
        var words: [UInt32] = [0xfeedfacf, 0x0100000c, subtype, 7, 1, 24, 1, 0, 0x1b, 24]
        words = words.map { $0.littleEndian }
        var bytes = words.withUnsafeBytes { Data($0) }
        bytes.append(contentsOf: UInt8(0)..<UInt8(16))
        return bytes
    }

    static func main() throws {
        let fm = FileManager.default
        let folder = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try fm.createDirectory(at: folder, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: folder) }
        let file = folder.appendingPathComponent("private loader sample")
        let link = folder.appendingPathComponent("link")
        for subtype: UInt32 in [0, 0x80000002] {
            let bytes = header(subtype: subtype)
            try bytes.write(to: file)
            let inspection = LoaderInspection.inspectFile(file)
            guard case .metadata = inspection else { preconditionFailure(inspection.summary) }
            let text = inspection.summary
            precondition(text.contains("not admitted for execution"))
            precondition(text.contains("no trusted image match"))
            precondition(text.contains("00010203-0405-0607-0809-0A0B0C0D0E0F"))
            precondition(text.contains("ARM64e not supported") == (subtype != 0))
            precondition(text.contains("Entry file offset: unavailable"))
            precondition(!text.contains(file.lastPathComponent) && !text.contains(folder.lastPathComponent))
            #if canImport(Darwin)
            precondition(LoaderInspection.coordinatedRead(file) == inspection)
            #endif
            let after = try Data(contentsOf: file)
            precondition(after == bytes)
        }
        try fm.createSymbolicLink(at: link, withDestinationURL: file)
        precondition(LoaderInspection.inspectFile(link) == .unsupported)
        precondition(LoaderInspection.inspectFile(folder) == .unsupported)
        try Data(header(subtype: 0).dropLast()).write(to: file)
        precondition(LoaderInspection.inspectFile(file) == .unsupported)
        try fm.removeItem(at: file)
        precondition(LoaderInspection.inspectFile(file) == .unsupported)
        print("ARM64/ARM64e metadata stays path-free; rejected symlink, directory, truncated and missing inputs")
    }
}
