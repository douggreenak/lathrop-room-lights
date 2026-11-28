// Records a room walk-through as keyframes: JPEG + ARKit camera pose (+ LiDAR depth when the phone has it).
//
// Works on every ARKit iPhone. Sensors are used as far as the phone has them:
//   all phones : camera + gyro/accelerometer fused by ARKit -> metric camera pose, gravity-aligned world
//   Pro phones : LiDAR scene depth, saved per keyframe, which helps most on blank walls
//
// A capture is a folder  Scan-<date>/  containing  frames/00001.jpg, depth/00001.f32 (if LiDAR), meta.json.
import Foundation
import ARKit
import CoreImage
import UIKit

struct FrameMeta: Codable {
    var id: Int
    var image: String
    var depth: String?
    var depthWidth: Int?
    var depthHeight: Int?
    var transform: [Float]          // ARKit camera-to-world, column-major 4x4, meters, y up
    var intrinsics: [Float]         // 3x3 column-major, in image pixels
}
struct ScanMeta: Codable {
    var version = 1
    var device: String
    var hasLiDAR: Bool
    var imageWidth: Int
    var imageHeight: Int
    var frames: [FrameMeta]
}

final class CaptureModel: NSObject, ObservableObject, ARSessionDelegate {
    @Published var recording = false
    @Published var frameCount = 0
    @Published var status = "Point the phone at the room and press Start."
    @Published var tooFast = false
    @Published var hasLiDAR = false
    @Published var supported = true
    @Published var coverage = Set<Int>()                 // viewing-direction cells seen so far
    @Published var lastExport: URL?

    static let yawCells = 12, pitchCells = 3
    let session = ARSession()
    private let queue = DispatchQueue(label: "capture", qos: .userInitiated)
    private let ci = CIContext()
    private var dir: URL?
    private var frames: [FrameMeta] = []
    private var lastKept: simd_float4x4?
    private var prev: (t: TimeInterval, m: simd_float4x4)?
    private var imgSize = (w: 0, h: 0)

    // How far the camera must move before another keyframe, and how fast it may move before we call it blurry.
    private let minMove: Float = 0.12, minTurn: Float = 10 * .pi / 180
    private let maxSpeed: Float = 0.6, maxTurnRate: Float = 70 * .pi / 180

    override init() {
        super.init()
        session.delegate = self
        session.delegateQueue = queue
    }

    func startPreview() {
        #if DEBUG
        if ProcessInfo.processInfo.arguments.contains("-uiDemo") { demo(); return }
        #endif
        guard ARWorldTrackingConfiguration.isSupported else {
            supported = false; status = "This device does not support ARKit. Run the app on an iPhone."; return }
        let cfg = ARWorldTrackingConfiguration()
        if ARWorldTrackingConfiguration.supportsFrameSemantics(.sceneDepth) { cfg.frameSemantics.insert(.sceneDepth) }
        DispatchQueue.main.async { self.hasLiDAR = cfg.frameSemantics.contains(.sceneDepth) }
        session.run(cfg, options: [.resetTracking, .removeExistingAnchors])
    }

    #if DEBUG
    /// Fills in fake state so the recording screen can be checked in the simulator (launch with -uiDemo).
    private func demo() {
        hasLiDAR = ProcessInfo.processInfo.arguments.contains("-uiDemoLiDAR")
        recording = true; frameCount = 87; tooFast = true
        coverage = Set((0..<12).map { 12 + $0 } + [0, 1, 2, 3, 4, 5, 6, 24, 25, 26])
        status = "Recording. Walk slowly along the walls, then a loop nearer the middle. Aim at walls, floor and ceiling."
    }
    #endif

    func start() {
        let f = DateFormatter(); f.dateFormat = "yyyy-MM-dd_HHmmss"
        let root = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Scan-" + f.string(from: Date()), isDirectory: true)
        try? FileManager.default.createDirectory(at: root.appendingPathComponent("frames"), withIntermediateDirectories: true)
        try? FileManager.default.createDirectory(at: root.appendingPathComponent("depth"), withIntermediateDirectories: true)
        queue.sync { dir = root; frames = []; lastKept = nil; prev = nil }
        DispatchQueue.main.async {
            self.frameCount = 0; self.coverage = []; self.lastExport = nil; self.recording = true
            self.status = "Recording. Walk slowly along the walls, then a loop nearer the middle. Aim at walls, floor and ceiling."
        }
    }

    func stop() {
        DispatchQueue.main.async { self.recording = false; self.status = "Saving..." }
        queue.async { [self] in
            guard let dir = dir else { return }
            let meta = ScanMeta(device: UIDevice.current.model, hasLiDAR: ARWorldTrackingConfiguration.supportsFrameSemantics(.sceneDepth),
                                imageWidth: imgSize.w, imageHeight: imgSize.h, frames: frames)
            if let data = try? JSONEncoder().encode(meta) { try? data.write(to: dir.appendingPathComponent("meta.json")) }
            if !meta.hasLiDAR { try? FileManager.default.removeItem(at: dir.appendingPathComponent("depth")) }
            let zip = zipFolder(dir)
            self.dir = nil
            DispatchQueue.main.async {
                self.lastExport = zip ?? dir
                self.status = "Saved \(meta.frames.count) frames. Share the file to your Mac (AirDrop works)."
            }
        }
    }

    private func zipFolder(_ dir: URL) -> URL? {
        var result: URL?
        var err: NSError?
        NSFileCoordinator().coordinate(readingItemAt: dir, options: [.forUploading], error: &err) { zipURL in
            let dest = dir.deletingLastPathComponent().appendingPathComponent(dir.lastPathComponent + ".zip")
            try? FileManager.default.removeItem(at: dest)
            if (try? FileManager.default.copyItem(at: zipURL, to: dest)) != nil { result = dest }
        }
        return result
    }

    // MARK: ARSessionDelegate (called on `queue`)
    func session(_ session: ARSession, didUpdate frame: ARFrame) {
        guard dir != nil else { return }
        let m = frame.camera.transform
        defer { prev = (frame.timestamp, m) }
        guard case .normal = frame.camera.trackingState else {
            DispatchQueue.main.async { self.status = "Tracking is poor. Slow down and aim at something with detail." }
            return
        }
        // speed since the previous frame
        var fast = false
        if let p = prev, frame.timestamp > p.t {
            let dt = Float(frame.timestamp - p.t)
            let move = simd_length(translation(m) - translation(p.m)) / dt
            let turn = angle(between: p.m, m) / dt
            fast = move > maxSpeed || turn > maxTurnRate
        }
        DispatchQueue.main.async { self.tooFast = fast }
        if fast { return }

        if let k = lastKept {
            let moved = simd_length(translation(m) - translation(k))
            let turned = angle(between: k, m)
            if moved < minMove && turned < minTurn { return }
        }
        keep(frame)
    }

    private func keep(_ frame: ARFrame) {
        guard let dir = dir else { return }
        let id = frames.count + 1
        let name = String(format: "%05d", id)
        let ciImage = CIImage(cvPixelBuffer: frame.capturedImage)
        let cs = CGColorSpace(name: CGColorSpace.sRGB)!
        guard let jpeg = ci.jpegRepresentation(of: ciImage, colorSpace: cs,
                                               options: [kCGImageDestinationLossyCompressionQuality as CIImageRepresentationOption: 0.92]) else { return }
        do { try jpeg.write(to: dir.appendingPathComponent("frames/\(name).jpg")) } catch { return }
        imgSize = (CVPixelBufferGetWidth(frame.capturedImage), CVPixelBufferGetHeight(frame.capturedImage))

        var depthName: String?, dw: Int?, dh: Int?
        if let sd = frame.sceneDepth {
            let (data, w, h) = depthBytes(sd)
            depthName = "depth/\(name).f32"; dw = w; dh = h
            try? data.write(to: dir.appendingPathComponent(depthName!))
        }
        let t = frame.camera.transform, K = frame.camera.intrinsics
        frames.append(FrameMeta(id: id, image: "frames/\(name).jpg", depth: depthName, depthWidth: dw, depthHeight: dh,
                                transform: flat(t), intrinsics: flat3(K)))
        lastKept = t
        let cell = viewCell(t)
        DispatchQueue.main.async { self.frameCount = id; self.coverage.insert(cell) }
    }

    /// Float32 meters, row-major. Pixels ARKit is not confident about become NaN so Object Capture ignores them.
    private func depthBytes(_ sd: ARDepthData) -> (Data, Int, Int) {
        let d = sd.depthMap
        CVPixelBufferLockBaseAddress(d, .readOnly); defer { CVPixelBufferUnlockBaseAddress(d, .readOnly) }
        let w = CVPixelBufferGetWidth(d), h = CVPixelBufferGetHeight(d)
        let stride = CVPixelBufferGetBytesPerRow(d) / MemoryLayout<Float32>.size
        let src = CVPixelBufferGetBaseAddress(d)!.assumingMemoryBound(to: Float32.self)
        var conf: UnsafeMutablePointer<UInt8>?; var cStride = 0
        if let c = sd.confidenceMap {
            CVPixelBufferLockBaseAddress(c, .readOnly)
            conf = CVPixelBufferGetBaseAddress(c)!.assumingMemoryBound(to: UInt8.self)
            cStride = CVPixelBufferGetBytesPerRow(c)
        }
        defer { if let c = sd.confidenceMap { CVPixelBufferUnlockBaseAddress(c, .readOnly) } }
        var out = [Float32](repeating: .nan, count: w * h)
        for y in 0..<h { for x in 0..<w {
            let v = src[y * stride + x]
            let ok = conf.map { Int($0[y * cStride + x]) >= ARConfidenceLevel.medium.rawValue } ?? true
            if ok && v.isFinite && v > 0 { out[y * w + x] = v }
        } }
        return (out.withUnsafeBufferPointer { Data(buffer: $0) }, w, h)
    }

    // MARK: geometry
    private func translation(_ m: simd_float4x4) -> SIMD3<Float> { SIMD3(m.columns.3.x, m.columns.3.y, m.columns.3.z) }
    private func angle(between a: simd_float4x4, _ b: simd_float4x4) -> Float {
        let qa = simd_quatf(a), qb = simd_quatf(b)
        let d = abs(simd_dot(qa.vector, qb.vector))
        return 2 * acos(min(1, d))
    }
    private func viewCell(_ m: simd_float4x4) -> Int {
        let f = -SIMD3(m.columns.2.x, m.columns.2.y, m.columns.2.z)       // camera looks down -z
        let yaw = atan2(f.x, -f.z)                                          // -pi...pi
        let pitch = asin(max(-1, min(1, f.y)))                              // -pi/2...pi/2
        let yc = min(Self.yawCells - 1, Int((yaw + .pi) / (2 * .pi) * Float(Self.yawCells)))
        let pc = pitch < -0.35 ? 0 : (pitch > 0.35 ? 2 : 1)                 // floor / wall / ceiling
        return pc * Self.yawCells + yc
    }
    private func flat(_ m: simd_float4x4) -> [Float] { (0..<4).flatMap { c in (0..<4).map { r in m[c][r] } } }
    private func flat3(_ m: simd_float3x3) -> [Float] { (0..<3).flatMap { c in (0..<3).map { r in m[c][r] } } }
}
