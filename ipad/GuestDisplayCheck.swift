import SwiftUI
import MetalKit
import Darwin

/// A separate, on-demand guest-to-drawable check. No app session or live JIT.
struct GuestDisplayCheck: View {
    @Environment(\.scenePhase) private var phase
    @State private var request = 0
    @State private var result = "Not run"

    var body: some View {
        Section {
            Label("Guest display", systemImage: "display")
                .font(.title2.weight(.semibold))
            Text("Check a guest redraw through Metal. Run again to swap the top colors.")
                .foregroundStyle(.secondary)
            Button(request == 0 ? "Check guest display" : "Redraw guest display") {
                result = "Checking…"
                request += 1
            }
            .buttonStyle(.bordered)
            if request > 0 && phase == .active {
                GuestDrawable(request: request) { submitted, message in
                    if request == submitted { result = message }
                }
                .frame(width: 128, height: 128)
                .accessibilityElement(children: .ignore)
                .accessibilityLabel("Guest display test pattern")
            }
            LabeledContent("Drawable", value: result)
        } footer: {
            Text("This tests a synthetic ARM64 frame, not a macOS desktop. Readback checks the GPU texture, not the screen.")
        }
        .onChange(of: phase) {
            if request > 0 { result = phase == .active ? "Checking…" : "Paused" }
        }
    }
}

private struct GuestDrawable: UIViewRepresentable {
    let request: Int
    let report: (Int, String) -> Void

    func makeUIView(context: Context) -> GuestMetalView {
        let view = GuestMetalView(frame: .zero, device: MTLCreateSystemDefaultDevice())
        view.isPaused = true
        view.enableSetNeedsDisplay = true
        view.autoResizeDrawable = false
        let edge = CGFloat(MP_IPAD_EDGE)
        view.drawableSize = CGSize(width: edge, height: edge)
        view.colorPixelFormat = .bgra8Unorm
        view.framebufferOnly = false // This diagnostic blits into and out of the drawable.
        return view
    }

    func updateUIView(_ view: GuestMetalView, context: Context) {
        view.report = report
        if view.request != request {
            view.request = request
            if view.device == nil {
                DispatchQueue.main.async { [weak view] in
                    guard let view else { return }
                    view.report?(view.request, "Metal unavailable")
                }
            } else {
                view.setNeedsDisplay()
            }
        }
    }

    static func dismantleUIView(_ view: GuestMetalView, coordinator: ()) {
        view.report = nil
    }
}

private final class GuestMetalView: MTKView {
    var report: ((Int, String) -> Void)?
    var request = 0
    private var revision = 0
    private lazy var commands = device?.makeCommandQueue()

    override func didMoveToWindow() {
        super.didMoveToWindow()
        revision += 1
        if window != nil { setNeedsDisplay() }
    }

    override func draw(_ rect: CGRect) {
        guard window != nil, request > 0, report != nil else { return }
        revision += 1
        let ticket = revision
        let submitted = request
        // SwiftUI may remove or replace this view while the GPU is working.
        let finish: @Sendable (String) -> Void = { [weak self] message in
            DispatchQueue.main.async { [weak self] in
                guard let self, self.revision == ticket, self.request == submitted,
                      self.window != nil else { return }
                self.report?(submitted, message)
            }
        }

        let size = Int(MP_IPAD_BYTES)
        let stride = Int(MP_IPAD_STRIDE)
        let edge = Int(MP_IPAD_EDGE)
        guard let device, let commands else {
            finish("Metal unavailable")
            return
        }
        // Each submission owns distinct buffers through completion. The C
        // probe releases its guest queue only after copying the checked frame.
        guard let upload = device.makeBuffer(length: size, options: .storageModeShared),
              let readback = device.makeBuffer(length: size, options: .storageModeShared),
              let command = commands.makeCommandBuffer() else {
            finish("Could not allocate display buffers")
            return
        }
        let pixels = upload.contents().bindMemory(to: UInt8.self, capacity: size)
        guard mp_ipad_display_probe(submitted.isMultiple(of: 2) ? 1 : 0, pixels, size) == 1 else {
            finish("Guest redraw failed")
            return
        }
        guard let drawable = currentDrawable, drawable.texture.width == edge,
              drawable.texture.height == edge,
              let blit = command.makeBlitCommandEncoder() else {
            finish("Drawable unavailable · try again")
            return
        }
        let origin = MTLOrigin(x: 0, y: 0, z: 0)
        let region = MTLSize(width: edge, height: edge, depth: 1)
        blit.copy(from: upload, sourceOffset: 0, sourceBytesPerRow: stride,
                  sourceBytesPerImage: 0, sourceSize: region, to: drawable.texture,
                  destinationSlice: 0, destinationLevel: 0, destinationOrigin: origin)
        blit.copy(from: drawable.texture, sourceSlice: 0, sourceLevel: 0,
                  sourceOrigin: origin, sourceSize: region, to: readback,
                  destinationOffset: 0, destinationBytesPerRow: stride, destinationBytesPerImage: 0)
        blit.endEncoding()
        command.addCompletedHandler { completed in
            guard completed.status == .completed else {
                finish("Metal command failed")
                return
            }
            let matched = memcmp(upload.contents(), readback.contents(), size) == 0
            finish(matched ? "Texture verified" : "Pixel mismatch")
        }
        command.present(drawable)
        command.commit()
    }
}
