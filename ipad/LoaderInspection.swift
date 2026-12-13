import Foundation

/// A path-free inventory, never a boot result. Don't retain the URL or a bookmark.
enum LoaderInspection: Equatable, Sendable {
    case unreadable
    case unsupported
    case metadata(String)

    var summary: String {
        switch self {
        case .unreadable:
            return "Couldn’t read this file. Choose an accessible, downloaded file."
        case .unsupported:
            return "No readable ARM64 metadata. The file may be incomplete or unsupported."
        case .metadata(let profile):
            return "Metadata only · not admitted for execution\n\n" + profile
        }
    }

    #if canImport(Darwin)
    /// Keep the whole coordinated operation, including the file close, inside the grant.
    /// Run off the main actor, as a Files provider may need to fetch its own copy.
    static func inspectSelection(_ url: URL) -> Self {
        guard url.isFileURL, url.startAccessingSecurityScopedResource() else { return .unreadable }
        defer { url.stopAccessingSecurityScopedResource() }
        return coordinatedRead(url)
    }

    static func coordinatedRead(_ url: URL) -> Self {
        var error: NSError?
        var result = Self.unreadable
        let coordinator = NSFileCoordinator(filePresenter: nil)
        coordinator.coordinate(readingItemAt: url, options: .withoutChanges, error: &error) { local in
            result = inspectFile(local)
        }
        return error == nil ? result : .unreadable
    }
    #endif

    static func inspectFile(_ url: URL) -> Self {
        guard url.isFileURL else { return .unreadable }
        var report = mp_bl_report()
        let status = url.withUnsafeFileSystemRepresentation { path in
            mp_bootloader_path(path, &report)
        }
        guard status == 1 else { return .unsupported }
        return withUnsafePointer(to: &report) { reportPointer in
            var descriptions: [String] = []
            for i in 0..<reportPointer.pointee.count {
                guard let slice = mp_bootloader_slice(reportPointer, i) else { return .unsupported }
                descriptions.append(describe(slice, number: i + 1))
            }
            return descriptions.isEmpty ? .unsupported : .metadata(descriptions.joined(separator: "\n\n"))
        }
    }

    private static func describe(_ pointer: UnsafePointer<mp_bl_slice>, number: UInt32) -> String {
        let slice = pointer.pointee
        let uuid = slice.has_uuid == 1 ? UUID(uuid: slice.uuid).uuidString : "missing"
        let entry = slice.entry_in_text == 1 ? "0x" + String(slice.entry_offset, radix: 16) : "unavailable"
        let architecture = slice.blockers & UInt32(MP_BL_ARM64E) != 0 ? "ARM64e" : "ARM64"
        var formats = Set<UInt16>()
        for i in 0..<slice.segment_count {
            if let segment = mp_bootloader_segment(pointer, i), segment.pointee.pointer_format != 0 {
                formats.insert(segment.pointee.pointer_format)
            }
        }
        let chains = formats.isEmpty ? "none reported" : formats.sorted().map { String($0) }.joined(separator: ", ")
        let labels: [(UInt32, String)] = [
            (UInt32(MP_BL_ROLE), "not a dynamic loader"),
            (UInt32(MP_BL_PLATFORM), "platform or version"),
            (UInt32(MP_BL_ARM64E), "ARM64e not supported"),
            (UInt32(MP_BL_SUBTYPE), "CPU subtype"),
            (UInt32(MP_BL_FAT), "universal container"),
            (UInt32(MP_BL_LAYOUT), "segment layout or size"),
            (UInt32(MP_BL_COMMANDS), "extra load commands"),
            (UInt32(MP_BL_CHAINS), "chained fixups"),
            (UInt32(MP_BL_FLAGS), "header flags"),
            (UInt32(MP_BL_ENTRY), "entry point"),
            (UInt32(MP_BL_IDENTITY), "loader ID or UUID"),
            (UInt32(MP_BL_UNPINNED), "no trusted image match")
        ]
        let blockers = labels.filter { $0.0 & slice.blockers != 0 }.map { $0.1 }
        return """
        Slice \(number) · \(architecture) (0x\(String(slice.raw_subtype, radix: 16)))
        UUID: \(uuid)
        Entry file offset: \(entry)
        Pointer formats: \(chains)
        Known blockers: \(blockers.joined(separator: ", "))
        """
    }
}
