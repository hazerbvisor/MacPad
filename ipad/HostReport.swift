import Foundation
#if canImport(Metal)
import Metal
#endif

/// This probe never loads guest code. A successful result only checks the host.
struct HostReport: Sendable {
    enum Graphics: Equatable, Sendable {
        case passed
        case unavailable
        case failed(String)

        var summary: String {
            switch self {
            case .passed: return "Pixel verified"
            case .unavailable: return "Metal unavailable"
            case let .failed(reason): return reason
            }
        }
    }

    let architecture: String
    let environment: String
    let osVersion: String
    let graphics: Graphics

    var description: String {
        """
        MacPad / host diagnostics
        Environment: \(environment)
        System: \(osVersion)
        CPU: \(architecture)
        Metal readback: \(graphics.summary)
        Guest runtime: not connected to this app
        """
    }

    static func collect() -> HostReport {
        #if arch(arm64)
        let architecture = "ARM64"
        #elseif arch(x86_64)
        let architecture = "x86-64"
        #else
        let architecture = "Other"
        #endif

        #if targetEnvironment(simulator)
        let environment = "Simulator"
        #elseif os(iOS)
        let environment = ProcessInfo.processInfo.isiOSAppOnMac ? "Mac (iPad app)" : "iPadOS app"
        #else
        let environment = "Development host"
        #endif

        return HostReport(architecture: architecture,
                          environment: environment,
                          osVersion: ProcessInfo.processInfo.operatingSystemVersionString,
                          graphics: checkMetal())
    }

    /// Render a solid magenta pixel offscreen, then inspect the actual GPU result.
    /// Keep the blocking wait on the worker task, not the SwiftUI main actor.
    private static func checkMetal() -> Graphics {
        #if canImport(Metal)
        guard let device = MTLCreateSystemDefaultDevice() else { return .unavailable }
        guard let queue = device.makeCommandQueue(),
              let buffer = queue.makeCommandBuffer() else {
            return .failed("Could not allocate a Metal command buffer")
        }
        let descriptor = MTLTextureDescriptor.texture2DDescriptor(
            pixelFormat: .rgba8Unorm, width: 1, height: 1, mipmapped: false
        )
        descriptor.usage = .renderTarget
        descriptor.storageMode = .shared
        guard let pixel = device.makeTexture(descriptor: descriptor) else {
            return .failed("Could not allocate the test pixel")
        }

        let pass = MTLRenderPassDescriptor()
        pass.colorAttachments[0].texture = pixel
        pass.colorAttachments[0].loadAction = .clear
        pass.colorAttachments[0].storeAction = .store
        pass.colorAttachments[0].clearColor = MTLClearColorMake(1, 0, 1, 1)
        guard let encoder = buffer.makeRenderCommandEncoder(descriptor: pass) else {
            return .failed("Render pass creation failed")
        }
        encoder.endEncoding()
        buffer.commit()
        buffer.waitUntilCompleted()
        guard buffer.status == .completed else { return .failed("Metal command failed") }

        var rgba = [UInt8](repeating: 0, count: 4)
        rgba.withUnsafeMutableBytes { bytes in
            if let address = bytes.baseAddress {
                pixel.getBytes(address, bytesPerRow: 4, from: MTLRegionMake2D(0, 0, 1, 1),
                               mipmapLevel: 0)
            }
        }
        return rgba == [255, 0, 255, 255] ? .passed : .failed("Unexpected pixel value")
        #else
        return .unavailable
        #endif
    }
}
