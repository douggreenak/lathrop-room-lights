import SwiftUI

@main
struct RoomLiveApp: App {
    @StateObject private var model: LiveModel
    init() {
        // Debug/test: -tcp 127.0.0.1:5760 talks to a test server instead of a cable-connected iPhone.
        var tcp: (String, UInt16)?
        let a = CommandLine.arguments
        if let i = a.firstIndex(of: "-tcp"), i + 1 < a.count {
            let parts = a[i + 1].split(separator: ":")
            if parts.count == 2, let p = UInt16(parts[1]) { tcp = (String(parts[0]), p) }
        }
        let m = LiveModel(tcp: tcp); m.start()
        #if DEBUG
        if let i = a.firstIndex(of: "-snapshot"), i + 1 < a.count { DebugSnapshots.schedule(a[i + 1], model: m) }
        #endif
        _model = StateObject(wrappedValue: m)
    }
    var body: some Scene {
        WindowGroup("Room Live") { ContentView(model: model).frame(minWidth: 980, minHeight: 640) }
    }
}

#if DEBUG
import SceneKit
/// Test aid: after the stream has run for a while, saves PNGs of the 3D view in each mode (works with no screen attached).
enum DebugSnapshots {
    static func schedule(_ base: String, model: LiveModel) {
        func save(_ name: String) {
            if let v = debugSceneView, let m = v.scene?.rootNode.childNode(withName: "mesh", recursively: false) {
                let (lo, hi) = m.boundingBox
                fputs("  mesh node: children \(m.childNodes.count) bbox \(lo) .. \(hi) hidden \(m.isHidden) url \(String(describing: model.meshURL?.lastPathComponent))\n", stderr)
            }
            fputs("snapshot \(name): frames \(model.frameCount) path \(model.path.count) cloud \(model.cloudPts.count) blurry \(model.blurryCount) preview \(model.preview.count) floorY \(model.floorY)\n", stderr)
            guard let v = debugSceneView else { return }
            let r = SCNRenderer(device: MTLCreateSystemDefaultDevice()); r.scene = v.scene; r.pointOfView = v.pointOfView
            let img = r.snapshot(atTime: 0, with: CGSize(width: 1100, height: 800), antialiasingMode: .multisampling4X)
            if let t = img.tiffRepresentation, let r = NSBitmapImageRep(data: t), let png = r.representation(using: .png, properties: [:]) {
                try? png.write(to: URL(fileURLWithPath: "\(base)-\(name).png")) }
        }
        let wait = Double(ProcessInfo.processInfo.environment["SNAP_DELAY"] ?? "40") ?? 40
        let steps: [(String, () -> Void)] = [
            ("overview", { model.mode = .overview; model.colorMode = .photo; model.reframe += 1 }),
            ("sharp", { model.colorMode = .sharp }),
            ("confidence", { model.colorMode = .confidence }),
            ("blurryspot", { model.colorMode = .photo; model.flyToNextBlurry() }),
            ("meshonly", { model.showDense = false; model.showTracked = false; model.showPath = false; model.mode = .overview; model.reframe += 1 }),
            ("phone", { model.mode = .phone }),
            ("top", { model.mode = .top }),
        ]
        func run(_ i: Int) {
            guard i < steps.count else { fputs("SNAPSHOTS DONE\n", stderr); return }
            steps[i].1()
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { save(steps[i].0); run(i + 1) }
        }
        // wait for the first textured model (up to 15 minutes), then take the pictures
        func ready(_ tries: Int) {
            if !model.meshInfo.isEmpty || tries > 180 || (ProcessInfo.processInfo.environment["SNAP_NOMESH"] != nil && model.fullReceived > 0 && model.fullReceived == model.fullTotal) {
                fputs("mesh: \(model.meshInfo) | dense \(model.denseCount) | full \(model.fullReceived)/\(model.fullTotal) | status \(model.previewStatus)\n", stderr); run(0) }
            else { DispatchQueue.main.asyncAfter(deadline: .now() + 5) { ready(tries + 1) } }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + wait) { ready(0) }
    }
}
#endif
