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
        precondition(LoaderInspection.entryProfile(slice) == nil)
        slice.raw_subtype = 2 // Missing capability bits: not the inspected ABI.
        precondition(LoaderInspection.format12(slice) == nil)
        slice.raw_subtype = 0x80000002
        precondition(LoaderInspection.format12(slice)?.contains("unconfirmed") == true)
        for status: UInt32 in [0, .max] {
            slice.entry7_status = status
            precondition(LoaderInspection.entryProfile(slice) == "Entry profile: not checked")
        }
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

    static func checkEntryProfile(_ file: URL) throws {
        precondition(CommandLine.arguments.count == 2, "Run sh ipad/check.sh")
        let wrapper = try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1]))
        let page = 16384, start = 2 * page
        let thin = wrapper.subdata(in: start..<(start + 9 * page))
        func inspect(_ bytes: Data, expecting text: String) throws {
            try bytes.write(to: file)
            let report = LoaderInspection.inspectFile(file)
            precondition(report.gate == "Metadata only · not admitted for execution")
            precondition(report.summary.contains("Entry profile: " + text), report.summary)
            precondition(!report.summary.contains(file.lastPathComponent))
            let after = try Data(contentsOf: file)
            precondition(after == bytes)
        }
        for bytes in [wrapper, thin] {
            try inspect(bytes, expecting: "layout matches · identity and cache unverified")
            var report = mp_bl_report()
            precondition(file.withUnsafeFileSystemRepresentation { mp_bootloader_path($0, &report) } == 1)
            let slice = withUnsafePointer(to: &report) { mp_bootloader_slice($0, 0)!.pointee }
            precondition(slice.text_offset == 0x422c && slice.text_size == 16 && slice.entry_offset == 0x4230)
            precondition(report.bytes_read <= MP_BL_READ_LIMIT)
        }
        // These still have five valid starts; the entry proof is stricter.
        for offset in [184 + 52, 184 + 56, 1672 + 72 + 16] {
            var changed = wrapper
            changed[start + offset] ^= 32 // alignment, relocation, segment name
            try inspect(changed, expecting: "mismatch · section records")
            precondition(LoaderInspection.inspectFile(file).summary.contains("5 page starts"))
        }
        var changed = thin
        changed[2168 + 18] = 11 // SDK older than minimum system
        try inspect(changed, expecting: "mismatch · header")
        changed = thin
        changed.swapAt(2504, 2520) // recognized commands in unsupported order
        try inspect(changed, expecting: "mismatch · load commands")
        changed = thin
        changed[8 * page + 86] = 255
        changed[8 * page + 87] = 255 // 0xffff: one fewer page start
        try inspect(changed, expecting: "mismatch · format 12")
        changed = wrapper
        changed.replaceSubrange(8..<12, with: [1, 0, 0, 12]) // another ARM64 slice
        let second = header(subtype: 3)
        changed.replaceSubrange(page..<(page + second.count), with: second)
        try inspect(changed, expecting: "mismatch · file size, slice count or alignment")
        print("Thin and FAT entry metadata, slice-local text bounds and seven mismatch checks passed")
    }

    static func main() throws {
        format12Checks()
        let fm = FileManager.default
        let folder = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try fm.createDirectory(at: folder, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: folder) }
        let file = folder.appendingPathComponent("private loader sample")
        let link = folder.appendingPathComponent("link")
        try checkEntryProfile(file)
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
