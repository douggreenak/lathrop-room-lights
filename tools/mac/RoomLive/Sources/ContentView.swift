import SwiftUI
import SceneKit
import ModelIO
import SceneKit.ModelIO

/// Points as small squares. With `colors`, each point keeps its own color (white diffuse so SceneKit does not tint it).
func pointCloudNode(_ pts: [SIMD3<Float>], colors: [SIMD3<Float>]? = nil, size: CGFloat, flat: NSColor = .white) -> SCNNode? {
    guard !pts.isEmpty else { return nil }
    let verts = pts.map { SCNVector3($0.x, $0.y, $0.z) }
    var sources = [SCNGeometrySource(vertices: verts)]
    if let c = colors, c.count == pts.count {
        let data = c.flatMap { [$0.x, $0.y, $0.z, 1] as [Float] }.withUnsafeBufferPointer { Data(buffer: $0) }   // typed: an untyped literal made SceneKit read garbage
        sources.append(SCNGeometrySource(data: data, semantic: .color, vectorCount: c.count, usesFloatComponents: true,
                                         componentsPerVector: 4, bytesPerComponent: 4, dataOffset: 0, dataStride: 16))
    }
    let idx = (0..<pts.count).map { UInt32($0) }
    let el = SCNGeometryElement(data: idx.withUnsafeBufferPointer { Data(buffer: $0) }, primitiveType: .point, primitiveCount: pts.count, bytesPerIndex: 4)
    el.pointSize = size; el.minimumPointScreenSpaceRadius = size / 2; el.maximumPointScreenSpaceRadius = size * 1.5
    let g = SCNGeometry(sources: sources, elements: [el])
    let m = SCNMaterial(); m.lightingModel = .constant; m.diffuse.contents = flat
    g.materials = [m]
    return SCNNode(geometry: g)
}

/// red (poor) -> amber -> green (good) for a value between `low` and `high`.
func qualityColor(_ v: Float, low: Float, high: Float) -> SIMD3<Float> {
    let t = max(0, min(1, (v - low) / max(1e-6, high - low)))
    return t < 0.5 ? SIMD3(1, 0.25 + 1.1 * t, 0.15) : SIMD3(1 - (t - 0.5) * 1.6, 0.85, 0.2)
}

/// Wire pyramid showing where the phone is and what it sees (camera looks down -z in ARKit).
func frustumNode() -> SCNNode {
    let d: Float = 0.5, hw: Float = 0.30, hh: Float = 0.22
    let o = SCNVector3(0, 0, 0)
    let c = [SCNVector3(-hw, hh, -d), SCNVector3(hw, hh, -d), SCNVector3(hw, -hh, -d), SCNVector3(-hw, -hh, -d)]
    let verts = [o] + c
    let idx: [UInt16] = [0, 1, 0, 2, 0, 3, 0, 4, 1, 2, 2, 3, 3, 4, 4, 1]
    let el = SCNGeometryElement(data: idx.withUnsafeBufferPointer { Data(buffer: $0) }, primitiveType: .line, primitiveCount: 8, bytesPerIndex: 2)
    let g = SCNGeometry(sources: [SCNGeometrySource(vertices: verts)], elements: [el])
    g.firstMaterial?.diffuse.contents = NSColor.yellow; g.firstMaterial?.lightingModel = .constant
    return SCNNode(geometry: g)
}

#if DEBUG
var debugSceneView: SCNView?
#endif

struct LiveScene: NSViewRepresentable {
    @ObservedObject var model: LiveModel
    final class Coord { var lastCloud = -1, lastPath = -1, lastPreview = -1, lastReframe = -1, lastBlurry = -1, lastFly = 0, lastMesh = -1, lastDense = -1, denseConsumed = 0; var loadingMesh = false; var lastMode: LiveModel.ViewMode?; var lastColorMode: LiveModel.ColorMode?; weak var view: SCNView? }
    func makeCoordinator() -> Coord { Coord() }

    func makeNSView(context: Context) -> SCNView {
        let v = SCNView(); v.scene = SCNScene(); v.allowsCameraControl = true;
        v.backgroundColor = NSColor(white: 0.06, alpha: 1)
        let cam = SCNNode(); cam.camera = SCNCamera(); cam.camera!.zNear = 0.05; cam.camera!.zFar = 300; cam.camera!.fieldOfView = 60
        cam.name = "cam"; cam.position = SCNVector3(0, 5, 6); cam.eulerAngles = SCNVector3(-0.6, 0, 0)
        v.scene!.rootNode.addChildNode(cam); v.pointOfView = cam
        for n in ["sparse", "path", "preview", "blurry", "dense", "mesh"] { let node = SCNNode(); node.name = n; v.scene!.rootNode.addChildNode(node) }
        let f = frustumNode(); f.name = "frustum"; f.isHidden = true; v.scene!.rootNode.addChildNode(f)
        let floor = SCNFloor(); floor.reflectivity = 0
        floor.firstMaterial?.diffuse.contents = NSColor(white: 0.11, alpha: 1); floor.firstMaterial?.lightingModel = .constant
        let fn = SCNNode(geometry: floor); fn.name = "floor"; v.scene!.rootNode.addChildNode(fn)
        context.coordinator.view = v
        #if DEBUG
        debugSceneView = v
        #endif
        return v
    }

    func updateNSView(_ v: SCNView, context: Context) {
        let c = context.coordinator, root = v.scene!.rootNode
        let cam = root.childNode(withName: "cam", recursively: false)!
        root.childNode(withName: "floor", recursively: false)?.position.y = CGFloat(model.floorY)

        if model.cloudVersion != c.lastCloud || model.colorMode != c.lastColorMode {
            c.lastCloud = model.cloudVersion; c.lastColorMode = model.colorMode
            let n = root.childNode(withName: "sparse", recursively: false)!; n.childNodes.forEach { $0.removeFromParentNode() }
            let med = model.medianSharp
            let cols: [SIMD3<Float>]
            switch model.colorMode {
            case .photo: cols = model.cloudCols
            case .sharp: cols = model.cloudSharp.map { qualityColor(Float($0 / med), low: 0.55, high: 0.9) }
            case .confidence: cols = model.cloudCount.map { qualityColor(Float($0), low: 2.5, high: 6) }
            }
            if let g = pointCloudNode(model.cloudPts, colors: cols, size: 4) { n.addChildNode(g) }
        }
        if model.path.count != c.lastPath || model.blurryCount != c.lastBlurry {
            c.lastPath = model.path.count; c.lastBlurry = model.blurryCount
            let n = root.childNode(withName: "path", recursively: false)!; n.childNodes.forEach { $0.removeFromParentNode() }
            let m = max(1, model.path.count - 1)
            let cols = model.path.indices.map { SIMD3<Float>(1, 0.55 + 0.4 * Float($0) / Float(m), 0.1) }      // orange -> yellow, newest brightest
            if let g = pointCloudNode(model.path, colors: cols, size: 6) { n.addChildNode(g) }
            let b = root.childNode(withName: "blurry", recursively: false)!; b.childNodes.forEach { $0.removeFromParentNode() }
            let bp = model.blurryFrames.filter { $0 < model.path.count }.map { model.path[$0] }
            if let g = pointCloudNode(bp, colors: bp.map { _ in SIMD3<Float>(1, 0.1, 0.1) }, size: 16) { b.addChildNode(g) }
        }
        if model.preview.count != c.lastPreview {
            c.lastPreview = model.preview.count
            let n = root.childNode(withName: "preview", recursively: false)!; n.childNodes.forEach { $0.removeFromParentNode() }
            if let g = pointCloudNode(model.preview.map { $0.0 }, colors: model.preview.map { $0.1 }, size: 3) { n.addChildNode(g) }
        }
        root.childNode(withName: "sparse", recursively: false)?.isHidden = !model.showTracked
        root.childNode(withName: "path", recursively: false)?.isHidden = !model.showPath
        root.childNode(withName: "preview", recursively: false)?.isHidden = !model.showRebuild
        root.childNode(withName: "blurry", recursively: false)?.isHidden = !model.showPath
        root.childNode(withName: "dense", recursively: false)?.isHidden = !model.showDense
        root.childNode(withName: "mesh", recursively: false)?.isHidden = !model.showMesh

        // Dense LiDAR surface: only the new chunks are added; earlier ones are never rebuilt.
        if model.denseVersion != c.lastDense {
            c.lastDense = model.denseVersion
            let dn = root.childNode(withName: "dense", recursively: false)!
            if model.denseChunks.count < c.denseConsumed { dn.childNodes.forEach { $0.removeFromParentNode() }; c.denseConsumed = 0 }
            while c.denseConsumed < model.denseChunks.count {
                let ch = model.denseChunks[c.denseConsumed]; c.denseConsumed += 1
                if let g = pointCloudNode(ch.pts, colors: ch.cols, size: 3) { dn.addChildNode(g) }
            }
        }
        // Textured model from Object Capture, placed with the phone's coordinates. Loaded off the main thread.
        if model.meshVersion != c.lastMesh && !c.loadingMesh {
            c.lastMesh = model.meshVersion
            let mn = root.childNode(withName: "mesh", recursively: false)!
            if let url = model.meshURL, let m = model.meshMatrix {
                c.loadingMesh = true
                DispatchQueue.global(qos: .userInitiated).async {
                    let asset = MDLAsset(url: url); asset.loadTextures()
                    let sc = SCNScene(mdlAsset: asset)
                    let holder = SCNNode(); sc.rootNode.childNodes.forEach { holder.addChildNode($0) }
                    holder.simdTransform = m
                    holder.enumerateHierarchy { n, _ in n.geometry?.materials.forEach { $0.lightingModel = .constant; $0.isDoubleSided = true } }   // no lights in this scene: show the texture as is
                    DispatchQueue.main.async {
                        mn.childNodes.forEach { $0.removeFromParentNode() }; mn.addChildNode(holder); c.loadingMesh = false
                        if model.meshVersion != c.lastMesh { c.lastMesh = -1 }       // a newer one finished meanwhile: pick it up on the next update
                    }
                }
            } else { mn.childNodes.forEach { $0.removeFromParentNode() } }
        }

        let fr = root.childNode(withName: "frustum", recursively: false)!
        if let M = model.latestPose { fr.simdTransform = M; fr.isHidden = model.mode == .phone }

        if model.flyTick != c.lastFly, let f = model.flyTarget {          // jump to where a blurry frame was taken
            c.lastFly = model.flyTick; v.allowsCameraControl = true
            cam.simdTransform = matrix_identity_float4x4
            cam.simdPosition = f.pos - f.fwd * 2.2 + SIMD3(0, 0.6, 0)
            let t = f.pos + f.fwd * 1.5; cam.look(at: SCNVector3(t.x, t.y, t.z))
            c.lastMode = model.mode; c.lastReframe = model.reframe
            return
        }
        // Camera modes
        if model.mode == .phone, let M = model.latestPose {
            v.allowsCameraControl = false
            cam.simdTransform = M; cam.camera?.fieldOfView = 70
        } else {
            v.allowsCameraControl = true; cam.camera?.fieldOfView = 55
            if c.lastMode != model.mode || c.lastReframe != model.reframe { frameScene(cam, top: model.mode == .top, mesh: root.childNode(withName: "mesh", recursively: false)) }
        }
        c.lastMode = model.mode; c.lastReframe = model.reframe
    }

    /// Looks at the middle of everything seen so far, far enough back to include it.
    private func frameScene(_ cam: SCNNode, top: Bool, mesh: SCNNode?) {
        var all = model.cloudPts + model.path
        if let m = mesh, !m.childNodes.isEmpty {                           // include the textured model's extent
            let (a, b) = m.boundingBox
            all += [SIMD3(Float(a.x), Float(a.y), Float(a.z)), SIMD3(Float(b.x), Float(b.y), Float(b.z))]
        }
        guard !all.isEmpty else { return }
        var lo = all[0], hi = all[0]
        for p in all { lo = simd_min(lo, p); hi = simd_max(hi, p) }
        let mid = (lo + hi) / 2, r = max(2, simd_length(hi - lo) / 2)
        cam.simdTransform = matrix_identity_float4x4
        if top { cam.simdPosition = SIMD3(mid.x, mid.y + r * 2.2, mid.z + 0.01) }
        else { cam.simdPosition = SIMD3(mid.x, mid.y + r * 0.9, mid.z + r * 1.8) }
        cam.look(at: SCNVector3(mid.x, mid.y, mid.z))
    }
}

struct ContentView: View {
    @ObservedObject var model: LiveModel
    var body: some View {
        HStack(spacing: 0) {
            ZStack(alignment: .topLeading) {
                LiveScene(model: model)
                VStack(alignment: .leading, spacing: 8) {
                    Picker("", selection: $model.mode) { ForEach(LiveModel.ViewMode.allCases, id: \.self) { Text($0.rawValue).tag($0) } }
                        .pickerStyle(.segmented).frame(width: 300).labelsHidden()
                    HStack { Text("Color points by").font(.caption)
                        Picker("", selection: $model.colorMode) { ForEach(LiveModel.ColorMode.allCases, id: \.self) { Text($0.rawValue).tag($0) } }
                            .pickerStyle(.segmented).frame(width: 240).labelsHidden() }
                    HStack(spacing: 12) {
                        Toggle("Tracked points", isOn: $model.showTracked)
                        Toggle("Textured model", isOn: $model.showMesh)
                        Toggle("LiDAR surface", isOn: $model.showDense)
                        Toggle("Path", isOn: $model.showPath)
                        Button("Re-frame") { model.reframe += 1 }.disabled(model.mode == .phone)
                    }.toggleStyle(.checkbox).font(.caption)
                }.padding(10).background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 10)).padding(10)
            }
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    Label(model.connection, systemImage: "cable.connector").font(.callout)
                    if let img = model.latestImage {
                        Image(nsImage: img).resizable().aspectRatio(contentMode: .fit).clipShape(RoundedRectangle(cornerRadius: 8))
                        Text("Latest frame the phone kept").font(.caption).foregroundStyle(.secondary)
                    }
                    HStack { Text("\(model.frameCount)").font(.system(size: 34, weight: .semibold)).monospacedDigit(); Text("frames"); Spacer()
                        Text(model.hasLiDAR ? "LiDAR" : "Camera + motion").font(.caption).padding(6).background(.quaternary, in: Capsule()) }
                    if model.fullTotal > 0 && model.fullReceived < model.fullTotal {
                        VStack(alignment: .leading, spacing: 3) {
                            Text("Full-size photos: \(model.fullReceived) of \(model.fullTotal)").font(.caption)
                            ProgressView(value: Double(model.fullReceived), total: Double(max(1, model.fullTotal)))
                            Text("They follow the live view over the cable. Keep it plugged in until this is done.").font(.caption2).foregroundStyle(.secondary)
                        }
                    }
                    Text("Directions filmed").font(.headline)
                    CoverageGrid(seen: model.coverage)
                    Text("Blur").font(.headline)
                    HStack {
                        Text(model.blurryCount == 0 ? "No blurry frames so far" : "\(model.blurryCount) of \(model.frameCount) frames are blurry")
                            .font(.callout)
                        Spacer()
                        Button("Next blurry spot") { model.flyToNextBlurry() }.disabled(model.blurryCount == 0)
                    }
                    Text("Red markers show where the phone was when a frame came out blurry. Go back and film those areas again, slowly.")
                        .font(.caption).foregroundStyle(.secondary)
                    Text("Textured model").font(.headline)
                    Text(model.previewStatus).font(.callout).fixedSize(horizontal: false, vertical: true)
                    if let p = model.alignedPct {
                        Meter(title: "Frames aligned", value: Double(p) / 100, text: "\(p)%", good: p >= 70)
                        if let d = model.driftCm { Meter(title: "Path drift", value: min(1, d / 30), text: String(format: "%.0f cm", d), good: d <= 10) }
                    }
                    if !model.hint.isEmpty { Text(model.hint).font(.callout.weight(.medium)).padding(10)
                        .background(Color.teal.opacity(0.2), in: RoundedRectangle(cornerRadius: 10)).fixedSize(horizontal: false, vertical: true) }
                    Text("Points build up as you film and get firmer each time another frame sees them. Color by Sharpness shows areas seen only through blurry frames; Confidence shows thin areas that need more passes. Yellow box: where the phone is pointing.")
                        .font(.caption).foregroundStyle(.secondary)
                    if let f = model.folder {
                        Button("Show capture in Finder") { NSWorkspace.shared.activateFileViewerSelecting([f]) }
                        Text("When done: python3 tools/scan_room.py \"\(f.path)\" -o scan").font(.caption2).textSelection(.enabled).foregroundStyle(.secondary)
                    }
                }.padding(16)
            }.frame(width: 340)
        }
    }
}

struct Meter: View {
    let title: String, value: Double, text: String, good: Bool
    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack { Text(title).font(.caption); Spacer(); Text(text).font(.caption.monospacedDigit()) }
            GeometryReader { g in ZStack(alignment: .leading) {
                Capsule().fill(.quaternary)
                Capsule().fill(good ? Color.teal : Color.orange).frame(width: g.size.width * max(0.03, value))
            } }.frame(height: 8)
        }
    }
}

struct CoverageGrid: View {
    let seen: Set<Int>
    var body: some View {
        VStack(spacing: 3) {
            ForEach([2, 1, 0], id: \.self) { row in
                HStack(spacing: 3) { ForEach(0..<LiveModel.yawCells, id: \.self) { col in
                    RoundedRectangle(cornerRadius: 3).fill(seen.contains(row * LiveModel.yawCells + col) ? Color.teal : Color.gray.opacity(0.3)).frame(height: 18) } }
            }
        }
    }
}
