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

    static func format12Checks() {
        var slice = mp_bl_slice()
        precondition(LoaderInspection.format12(slice) == nil)
        slice.raw_subtype = 2 // Missing capability bits: not the inspected ABI.
        precondition(LoaderInspection.format12(slice) == nil)
        slice.raw_subtype = 0x80000002
        precondition(LoaderInspection.format12(slice)?.contains("unconfirmed") == true)
        slice.arm64e_starts = 5
        precondition(LoaderInspection.format12(slice) == "Format 12: 5 page starts · structure only")
        for (mask, label): (UInt32, String) in [
            (1, "header or entry"), (2, "segment layout"), (4, "starts table"),
            (8, "pointer format or page size"), (16, "page start"),
            (32, "auxiliary commands"), (0x2c, "starts table, pointer format or page size, auxiliary commands"),
            (64, "unconfirmed structure")
        ] {
            slice.arm64e_issues = mask
            let detail = LoaderInspection.format12(slice)!
            precondition(detail.contains(label) && !detail.contains("5 page starts"))
        }
        precondition(LoaderInspection.unreadable.gate == "File unavailable")
        precondition(LoaderInspection.unsupported.gate == "Unsupported metadata")
    }

    static func main() throws {
        format12Checks()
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
            precondition(inspection.gate == "Metadata only · not admitted for execution")
            precondition(text.contains("Segments: 0"))
            precondition(text.contains("Format 12: header or entry") == (subtype != 0))
            precondition(!text.contains("structure only"))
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
