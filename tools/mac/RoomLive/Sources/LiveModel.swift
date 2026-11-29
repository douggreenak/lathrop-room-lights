// Receives keyframes from the phone, saves them as a normal Room Capture folder (so tools/scan_room.py can build
// the final model from it), keeps a live picture, and every so often runs a quick Object Capture rebuild
// to report how well the frames line up and how far the camera path has drifted from the phone's tracking.
import Foundation
import simd
import SwiftUI
import ImageIO
import CoreGraphics

struct WireFrame: Codable { var frame: CapFrame; var jpegBytes: Int; var depthBytes: Int; var pointBytes: Int }
struct CapFrame: Codable { var id: Int; var image: String; var depth: String?; var depthWidth: Int?; var depthHeight: Int?
                           var transform: [Float]; var intrinsics: [Float] }
struct CapMeta: Codable { var version = 1; var device: String; var hasLiDAR: Bool; var imageWidth: Int; var imageHeight: Int; var frames: [CapFrame] }

final class LiveModel: ObservableObject {
    @Published var connection = "Looking for an iPhone on the cable..."
    @Published var frameCount = 0
    @Published var hasLiDAR = false
    @Published var coverage = Set<Int>()
    @Published var path: [SIMD3<Float>] = []
    // The growing cloud. Only touched on the main thread; `cloudVersion` ticks (at most twice a second) when it changed.
    @Published var cloudVersion = 0
    var cloudPts: [SIMD3<Float>] = []
    var cloudCols: [SIMD3<Float>] = []
    var cloudSharp: [Float] = []            // best raw sharpness of any frame that saw the point
    var cloudCount: [UInt8] = []            // how many frames saw it
    private var cloudIndex: [SIMD3<Int32>: Int] = [:]
    private var cloudDirty = false
    // Per-keyframe quality
    var poses: [simd_float4x4] = []
    var frameSharpRaw: [Float] = []
    @Published var blurryFrames: [Int] = []          // indices into `poses`
    @Published var blurryCount = 0
    @Published var sharpness: Double?                // 0...1 of the median, for the panel
    @Published var flyTick = 0
    var flyTarget: (pos: SIMD3<Float>, fwd: SIMD3<Float>)?
    private var blurryCursor = -1
    enum ColorMode: String, CaseIterable { case photo = "Photo", sharp = "Sharpness", confidence = "Confidence" }
    @Published var colorMode: ColorMode = .photo
    @Published var latestImage: NSImage?
    @Published var latestPose: simd_float4x4?
    @Published var floorY: Float = -1.4
    @Published var preview: [(SIMD3<Float>, SIMD3<Float>)] = []      // position, color of the last quick rebuild
    @Published var previewStatus = "The textured model first appears after about 30 frames."
    // Textured model from Object Capture, refreshed back to back; shown in the phone's world coordinates.
    @Published var meshVersion = 0
    var meshURL: URL?
    var meshMatrix: simd_float4x4?
    @Published var meshInfo = ""
    @Published var showMesh = true
    @Published var showDense = true
    // Dense colored surface from LiDAR depth: appended in chunks, never rebuilt.
    @Published var denseVersion = 0
    var denseChunks: [(pts: [SIMD3<Float>], cols: [SIMD3<Float>])] = []
    @Published var denseCount = 0
    private var denseIndex = Set<SIMD3<Int32>>()
    private var denseTotal = 0
    private var meshBuilds = 0
    private var workRoot: URL?                       // receive-thread copy of the scan folder
    private var fullIDs = Set<Int>()                    // frames whose full-size photo has arrived (these can go to Object Capture)
    private var sock: Int32 = -1
    @Published var fullReceived = 0
    @Published var fullTotal = 0
    @Published var alignedPct: Int?
    @Published var driftCm: Double?
    @Published var scale: Double?
    @Published var hint = ""
    @Published var folder: URL?
    enum ViewMode: String, CaseIterable { case overview = "Overview", phone = "Phone view", top = "Top" }
    @Published var mode: ViewMode = .overview
    @Published var showTracked = true
    @Published var showRebuild = true
    @Published var showPath = true
    @Published var reframe = 0

    static let yawCells = 12
    private var frames: [CapFrame] = []
    private var seen = Set<Int>()
    private var meta = CapMeta(device: "iPhone", hasLiDAR: false, imageWidth: 0, imageHeight: 0, frames: [])
    private var pending: [SIMD3<Int32>: (p: SIMD3<Float>, sharp: Float)] = [:]   // seen once so far; shown when a second frame agrees
    private var lastPreviewCount = 0
    private var previewRunning = false
    private let work = DispatchQueue(label: "live.work")
    private var tcp: (String, UInt16)?
    private var stop = false

    init(tcp: (String, UInt16)?) { self.tcp = tcp }

    // MARK: connection loop
    func start() {
        DispatchQueue.main.async {
            Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
                guard let self = self, self.cloudDirty else { return }
                self.cloudDirty = false; self.cloudVersion += 1
                if self.cloudPts.count > 300 {
                    let ys = self.cloudPts.map { $0.y }.sorted(); self.floorY = ys[Int(Double(ys.count - 1) * 0.02)]
                }
            }
        }
        Thread.detachNewThread { [weak self] in
            while let self = self, !self.stop {
                var fd: Int32?
                if let t = self.tcp { fd = tcpConnect(host: t.0, port: t.1); self.setStatus(fd == nil ? "Waiting for the phone app (\(t.0):\(t.1))..." : "Connected (test link)") }
                else {
                    let devs = USBMux.listDevices()
                    if devs.isEmpty { self.setStatus("No iPhone found. Plug it in with the cable, unlock it, and tap Trust.") }
                    else if let d = devs.first {
                        fd = USBMux.connect(deviceID: d.id, port: 5760)
                        self.setStatus(fd == nil ? "iPhone found. Open the Room Capture app on it." : "Connected to the iPhone")
                    }
                }
                if let fd = fd { self.receive(fd); close(fd); self.flushMeta(); self.setStatus("Connection lost. Reconnecting...") }
                Thread.sleep(forTimeInterval: 2)
            }
        }
    }
    private func setStatus(_ s: String) { DispatchQueue.main.async { if self.connection != s { self.connection = s } } }

    private func receive(_ fd: Int32) {
        sock = fd
        defer { sock = -1 }
        while true {
            guard let h = USBMux.readExact(fd, 5) else { return }
            let len = Int(h.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }.bigEndian) - 1
            let type = h[4]
            guard len >= 0, len < 200_000_000, let body = USBMux.readExact(fd, len) else { return }
            if type == 1 { handleHello(body) } else if type == 2 { handleFrame(body) } else if type == 3 { handleFull(body) }
        }
    }

    private func send(_ type: UInt8, _ payload: Data) {
        guard sock >= 0 else { return }
        var len = UInt32(payload.count + 1).bigEndian
        var d = Data(bytes: &len, count: 4); d.append(type); d.append(payload)
        d.withUnsafeBytes { raw in var off = 0
            while off < d.count { let n = write(sock, raw.baseAddress! + off, d.count - off); if n <= 0 { break }; off += n } }
    }

    private func handleHello(_ d: Data) {
        guard let j = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else { return }
        let named = (j["scan"] as? String).flatMap { $0.isEmpty ? nil : $0 }
        let scan = named ?? "Scan-live"
        let root = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("RoomLive", isDirectory: true).appendingPathComponent(scan, isDirectory: true)
        if workRoot != root {
            workRoot = root                         // set at once: frames can arrive before the main thread publishes `folder`
            for sub in ["frames", "live", "depth", "points"] { try? FileManager.default.createDirectory(at: root.appendingPathComponent(sub), withIntermediateDirectories: true) }
            frames = []; seen = []; pending = [:]; lastPreviewCount = 0; denseIndex = []; denseTotal = 0; fullIDs = []
            meta = CapMeta(device: j["device"] as? String ?? "iPhone", hasLiDAR: j["hasLiDAR"] as? Bool ?? false,
                           imageWidth: j["imageWidth"] as? Int ?? 0, imageHeight: j["imageHeight"] as? Int ?? 0, frames: [])
            DispatchQueue.main.async {
                self.folder = root; self.frameCount = 0; self.coverage = []; self.path = []; self.preview = []; self.latestImage = nil
                self.cloudPts = []; self.cloudCols = []; self.cloudSharp = []; self.cloudCount = []; self.cloudIndex = [:]
                self.poses = []; self.frameSharpRaw = []; self.blurryFrames = []; self.blurryCount = 0; self.sharpness = nil; self.blurryCursor = -1
                self.cloudVersion += 1; self.denseChunks = []; self.denseCount = 0; self.denseVersion += 1
                self.meshURL = nil; self.meshMatrix = nil; self.meshVersion += 1; self.meshInfo = ""
                self.alignedPct = nil; self.driftCm = nil; self.scale = nil; self.hint = ""
                self.hasLiDAR = self.meta.hasLiDAR; self.fullReceived = 0; self.fullTotal = 0
            }
            if named != nil { reopen(root) }
        }
        guard named != nil else { return }
        send(5, (try? JSONSerialization.data(withJSONObject: ["scan": scan, "have": fullIDs.sorted()])) ?? Data())
    }

    /// An earlier scan with this name is on disk (adding to a scan): load it and rebuild the live picture from its files.
    private func reopen(_ root: URL) {
        guard let d = try? Data(contentsOf: root.appendingPathComponent("meta.json")),
              let old = try? JSONDecoder().decode(CapMeta.self, from: d), !old.frames.isEmpty else { return }
        meta.imageWidth = old.imageWidth; meta.imageHeight = old.imageHeight; meta.hasLiDAR = old.hasLiDAR
        DispatchQueue.main.async { self.previewStatus = "Reopening the earlier scan (\(old.frames.count) frames)..." }
        for f in old.frames.sorted(by: { $0.id < $1.id }) {
            let base = ((f.image as NSString).lastPathComponent as NSString).deletingPathExtension
            guard let live = try? Data(contentsOf: root.appendingPathComponent("live/\(base).jpg")),
                  FileManager.default.fileExists(atPath: root.appendingPathComponent(f.image).path) else { continue }
            let depth = f.depth.flatMap { try? Data(contentsOf: root.appendingPathComponent($0)) } ?? Data()
            let pts = (try? Data(contentsOf: root.appendingPathComponent("points/\(base).f32"))) ?? Data()
            seen.insert(f.id); frames.append(f); fullIDs.insert(f.id)
            ingest(f, jpeg: live, depth: depth, pts: pts)
        }
        meta.frames = frames
        DispatchQueue.main.async { self.fullReceived = self.fullIDs.count; self.fullTotal = self.frames.count; self.previewStatus = "Reopened \(self.frames.count) frames. Aim the phone at the area you scanned before." }
    }

    /// Full-size photo for a frame whose live packet came earlier.
    private func handleFull(_ d: Data) {
        guard let root = workRoot, d.count > 4 else { return }
        let id = Int(d.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }.bigEndian)
        try? d.subdata(in: 4..<d.count).write(to: root.appendingPathComponent(String(format: "frames/%05d.jpg", id)))
        fullIDs.insert(id)
        let got = fullIDs.count, total = frames.count
        DispatchQueue.main.async { self.fullReceived = got; self.fullTotal = total }
        if got % 5 == 0 { flushMeta() }
        maybePreview()
    }

    private func maybePreview() {
        if fullIDs.count >= 30 && fullIDs.count - lastPreviewCount >= 12 && !previewRunning { runPreview() }
    }

    private func handleFrame(_ d: Data) {
        guard let root = workRoot, d.count > 4 else { return }
        let jl = Int(d.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }.bigEndian)
        guard 4 + jl <= d.count, let w = try? JSONDecoder().decode(WireFrame.self, from: d.subdata(in: 4..<(4 + jl))) else { return }
        guard !seen.contains(w.frame.id) else { return }                   // replay after reconnect
        var o = 4 + jl
        let jpeg = d.subdata(in: o..<(o + w.jpegBytes)); o += w.jpegBytes
        let depth = d.subdata(in: o..<(o + w.depthBytes)); o += w.depthBytes
        let pts = d.subdata(in: o..<(o + w.pointBytes))
        let base = ((w.frame.image as NSString).lastPathComponent as NSString).deletingPathExtension
        try? jpeg.write(to: root.appendingPathComponent("live/\(base).jpg"))
        if let dn = w.frame.depth, !depth.isEmpty { try? depth.write(to: root.appendingPathComponent(dn)) }
        if !pts.isEmpty { try? pts.write(to: root.appendingPathComponent("points/\(base).f32")) }
        seen.insert(w.frame.id); frames.append(w.frame)
        meta.frames = frames
        if frames.count % 5 == 0 { flushMeta() }
        let total = frames.count
        DispatchQueue.main.async { self.fullTotal = total }
        ingest(w.frame, jpeg: jpeg, depth: depth, pts: pts)
    }

    /// Turns one frame (preview photo, depth, tracked points) into the live picture: path, colored points, blur score, dense surface.
    private func ingest(_ fr: CapFrame, jpeg: Data, depth: Data, pts: Data) {
        let w = WireFrame(frame: fr, jpegBytes: 0, depthBytes: 0, pointBytes: 0)
        // The phone's first hello can arrive before it knows the image size (0). The principal point sits near the middle of the image,
        // so twice the principal point recovers the size. Without it every depth pixel lands on one ray (streaks).
        if meta.imageWidth <= 0, fr.intrinsics.count == 9, fr.intrinsics[6] > 0, fr.intrinsics[7] > 0 {
            meta.imageWidth = Int((fr.intrinsics[6] * 2).rounded()); meta.imageHeight = Int((fr.intrinsics[7] * 2).rounded())
        }
        let t = w.frame.transform
        let pos = SIMD3<Float>(t[12], t[13], t[14])
        let f = SIMD3<Float>(-t[8], -t[9], -t[10])
        let yaw = atan2(f.x, -f.z), pitch = asin(max(-1, min(1, f.y)))
        let cell = (pitch < -0.35 ? 0 : (pitch > 0.35 ? 2 : 1)) * Self.yawCells
            + min(Self.yawCells - 1, Int((yaw + .pi) / (2 * .pi) * Float(Self.yawCells)))
        // Colors come from the photo itself: project each point back into this frame.
        let thumb = thumbnail(jpeg, maxSide: 640)
        let scale = Float(thumb?.w ?? 1) / Float(max(1, meta.imageWidth))
        let K = w.frame.intrinsics
        let M = simd_float4x4(columns: (SIMD4(t[0], t[1], t[2], t[3]), SIMD4(t[4], t[5], t[6], t[7]),
                                        SIMD4(t[8], t[9], t[10], t[11]), SIMD4(t[12], t[13], t[14], t[15])))
        let inv = M.inverse
        func color(_ p: SIMD3<Float>) -> SIMD3<Float>? {
            guard let th = thumb, K.count == 9 else { return nil }
            let c = inv * SIMD4(p.x, p.y, p.z, 1)
            guard c.z < -0.1 else { return nil }
            let u = (K[0] * c.x / -c.z + K[6]) * scale, v = (K[7] - K[4] * c.y / -c.z) * scale
            guard u >= 0, v >= 0, Int(u) < th.w, Int(v) < th.h else { return nil }
            let o = (Int(v) * th.w + Int(u)) * 4
            return SIMD3(Float(th.rgba[o]), Float(th.rgba[o + 1]), Float(th.rgba[o + 2])) / 255
        }
        let sharp = thumb.map { laplacianVariance($0.rgba, w: $0.w, h: $0.h) } ?? 0
        // LiDAR depth -> dense colored points in the phone's world (2 cm cells, first come first kept)
        if w.frame.depth != nil, let dw = w.frame.depthWidth, let dh = w.frame.depthHeight, depth.count == dw * dh * 4,
           let th = thumb, K.count == 9, denseTotal < 3_000_000 {
            var newP = [SIMD3<Float>](), newC = [SIMD3<Float>]()
            let imgW = Float(meta.imageWidth), imgH = Float(meta.imageHeight)
            depth.withUnsafeBytes { raw in
                let dd = raw.bindMemory(to: Float.self)
                for y in stride(from: 0, to: dh, by: 2) { for x in stride(from: 0, to: dw, by: 2) {
                    let d = dd[y * dw + x]
                    guard d.isFinite, d > 0.2, d < 5 else { continue }
                    let u = (Float(x) + 0.5) * imgW / Float(dw), v = (Float(y) + 0.5) * imgH / Float(dh)
                    let pc = SIMD4<Float>((u - K[6]) / K[0] * d, -(v - K[7]) / K[4] * d, -d, 1)
                    let wp = M * pc
                    let p = SIMD3(wp.x, wp.y, wp.z)
                    let key = SIMD3<Int32>(Int32(floor(p.x * 50)), Int32(floor(p.y * 50)), Int32(floor(p.z * 50)))
                    if denseIndex.insert(key).inserted {
                        let tx = min(th.w - 1, Int(u * scale)), ty = min(th.h - 1, Int(v * scale)); let o = (ty * th.w + tx) * 4
                        newP.append(p); newC.append(SIMD3(Float(th.rgba[o]), Float(th.rgba[o + 1]), Float(th.rgba[o + 2])) / 255)
                    }
                } }
            }
            if !newP.isEmpty { denseTotal += newP.count
                DispatchQueue.main.async { self.denseChunks.append((newP, newC)); self.denseCount = self.denseTotal; self.denseVersion += 1 } }
        }
        // (position, color, 3 cm cell) for every point this frame saw that projects into the photo
        var seenPts = [(SIMD3<Float>, SIMD3<Float>?, SIMD3<Int32>)]()
        pts.withUnsafeBytes { raw in
            let fl = raw.bindMemory(to: Float.self)
            for i in stride(from: 0, to: fl.count - 2, by: 3) {
                let p = SIMD3(fl[i], fl[i + 1], fl[i + 2])
                let key = SIMD3<Int32>(Int32(floor(p.x * 33)), Int32(floor(p.y * 33)), Int32(floor(p.z * 33)))
                seenPts.append((p, color(p), key))
            }
        }
        let img = thumb.flatMap { th -> NSImage? in
            th.cg.map { NSImage(cgImage: $0, size: NSSize(width: th.w, height: th.h)) } }
        DispatchQueue.main.async {
            self.frameCount = self.frames.count; self.path.append(pos); self.coverage.insert(cell)
            self.latestPose = M; if let img = img { self.latestImage = img }
            self.poses.append(M); self.frameSharpRaw.append(sharp)
            for (p, col, key) in seenPts {
                if let idx = self.cloudIndex[key] {                              // already shown: it just got firmer
                    if self.cloudCount[idx] < 250 { self.cloudCount[idx] += 1 }
                    if sharp > self.cloudSharp[idx] { self.cloudSharp[idx] = sharp; if let c = col { self.cloudCols[idx] = c } }
                } else if let first = self.pending[key] {                        // second frame agrees: show it
                    guard let c = col else { continue }
                    self.cloudIndex[key] = self.cloudPts.count
                    self.cloudPts.append(first.p); self.cloudCols.append(c)
                    self.cloudSharp.append(max(first.sharp, sharp)); self.cloudCount.append(2)
                    self.pending[key] = nil
                } else { self.pending[key] = (p, sharp) }
            }
            self.updateQuality()
            self.cloudDirty = true
        }
    }

    /// A frame is blurry when it is much less sharp than this scan's typical frame.
    private func updateQuality() {
        guard frameSharpRaw.count >= 8 else { return }
        let med = frameSharpRaw.sorted()[frameSharpRaw.count / 2]
        guard med > 0 else { return }
        let bad = frameSharpRaw.indices.filter { frameSharpRaw[$0] < 0.55 * med }
        blurryFrames = bad; blurryCount = bad.count
        sharpness = Double(min(1, (frameSharpRaw.last ?? 0) / med))
    }
    var medianSharp: Float { frameSharpRaw.isEmpty ? 1 : max(1e-6, frameSharpRaw.sorted()[frameSharpRaw.count / 2]) }

    /// Moves the 3D view to where the next blurry frame was taken, looking the way the phone looked.
    func flyToNextBlurry() {
        guard !blurryFrames.isEmpty else { return }
        blurryCursor = (blurryCursor + 1) % blurryFrames.count
        let M = poses[blurryFrames[blurryCursor]]
        flyTarget = (SIMD3(M.columns.3.x, M.columns.3.y, M.columns.3.z), -SIMD3(M.columns.2.x, M.columns.2.y, M.columns.2.z))
        mode = .overview; flyTick += 1
    }

    func flushMeta() {
        guard let root = workRoot, let data = try? JSONEncoder().encode(meta) else { return }
        try? data.write(to: root.appendingPathComponent("meta.json"))
    }

    // MARK: quick rebuild
    private func roscanPath() -> String? {
        if let e = ProcessInfo.processInfo.environment["ROOMSCAN"] { return e }
        let src = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
            .deletingLastPathComponent().appendingPathComponent("roomscan")                   // tools/mac/roomscan
        let files = ((try? FileManager.default.contentsOfDirectory(atPath: src.path)) ?? []).filter { $0.hasSuffix(".swift") }.sorted()
        guard !files.isEmpty else { return nil }
        let cache = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0].appendingPathComponent("RoomLive")
        try? FileManager.default.createDirectory(at: cache, withIntermediateDirectories: true)
        let exe = cache.appendingPathComponent("roomscan")
        let newest = files.compactMap { try? FileManager.default.attributesOfItem(atPath: src.appendingPathComponent($0).path)[.modificationDate] as? Date }.max() ?? .distantPast
        let have = (try? FileManager.default.attributesOfItem(atPath: exe.path)[.modificationDate] as? Date) ?? .distantPast
        if have < newest {
            DispatchQueue.main.async { self.previewStatus = "Building the scanner (one time)..." }
            let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/bin/xcrun")
            p.arguments = ["swiftc", "-O"] + files.map { src.appendingPathComponent($0).path } + ["-o", exe.path]
            try? p.run(); p.waitUntilExit()
            if p.terminationStatus != 0 { return nil }
        }
        return exe.path
    }

    private func runPreview() {
        previewRunning = true; lastPreviewCount = frames.count
        flushMeta()
        guard let root = workRoot else { previewRunning = false; return }
        // Use at most 160 frames, spread over the whole walk, so each rebuild stays quick as the scan grows.
        let all = frames.filter { fullIDs.contains($0.id) }
        let pick: [CapFrame] = all.count <= 160 ? all : (0..<160).map { all[$0 * (all.count - 1) / 159] }
        meshBuilds += 1; let build = meshBuilds
        DispatchQueue.main.async { self.previewStatus = "Building the textured model from \(pick.count) of \(all.count) frames..." }
        work.async { [self] in
            defer { previewRunning = false }
            guard let exe = roscanPath() else { DispatchQueue.main.async { self.previewStatus = "Could not find or build tools/mac/roomscan." }; return }
            let tmp = FileManager.default.temporaryDirectory
            let out = tmp.appendingPathComponent("roomlive_model_\(build)", isDirectory: true)
            try? FileManager.default.removeItem(at: out)
            // Work on a snapshot so frames arriving during the rebuild do not change the folder under it.
            let snap = tmp.appendingPathComponent("roomlive_snap", isDirectory: true)
            try? FileManager.default.removeItem(at: snap)
            try? FileManager.default.createDirectory(at: snap, withIntermediateDirectories: true)
            for sub in ["frames", "depth"] { try? FileManager.default.createSymbolicLink(at: snap.appendingPathComponent(sub), withDestinationURL: root.appendingPathComponent(sub)) }
            var snapMeta = meta; snapMeta.frames = pick
            try? JSONEncoder().encode(snapMeta).write(to: snap.appendingPathComponent("meta.json"), options: .atomic)
            let p = Process(); p.executableURL = URL(fileURLWithPath: exe)
            p.arguments = [snap.path, out.path, "reduced", "2000", "0"]
            let pipe = Pipe(); p.standardOutput = pipe; p.standardError = Pipe()
            do { try p.run() } catch { DispatchQueue.main.async { self.previewStatus = "Model build failed to start." }; return }
            let text = String(data: pipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
            p.waitUntilExit()
            self.finishPreview(text, out: out, used: pick.count, of: all.count, build: build)
        }
    }

    private func finishPreview(_ text: String, out: URL, used: Int, of total: Int, build: Int) {
        func grab(_ pattern: String) -> [Double] {
            guard let re = try? NSRegularExpression(pattern: pattern), let m = re.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) else { return [] }
            return (1..<m.numberOfRanges).compactMap { Double((text as NSString).substring(with: m.range(at: $0))) }
        }
        let al = grab(#"Alignment: (\d+) of (\d+) frames"#)
        let fit = grab(#"scale ([\d.]+), camera path fits within ([\d.]+) cm"#)
        var matrix: simd_float4x4?
        if let d = try? Data(contentsOf: out.appendingPathComponent("alignment.json")),
           let j = try? JSONSerialization.jsonObject(with: d) as? [String: Any], let m = j["matrix"] as? [Double], m.count == 16 {
            matrix = simd_float4x4(columns: (SIMD4(Float(m[0]), Float(m[1]), Float(m[2]), Float(m[3])), SIMD4(Float(m[4]), Float(m[5]), Float(m[6]), Float(m[7])),
                                             SIMD4(Float(m[8]), Float(m[9]), Float(m[10]), Float(m[11])), SIMD4(Float(m[12]), Float(m[13]), Float(m[14]), Float(m[15]))))
        }
        let usdz = out.appendingPathComponent("model.usdz")
        let haveMesh = FileManager.default.fileExists(atPath: usdz.path)
        DispatchQueue.main.async {
            guard al.count == 2 else { self.previewStatus = "The model build did not finish. Keep going, with more overlap."; return }
            let pct = Int(100 * al[0] / max(1, al[1]))
            self.alignedPct = pct
            if fit.count == 2 { self.scale = fit[0]; self.driftCm = fit[1] } else { self.scale = nil; self.driftCm = nil }
            if haveMesh, let m = matrix {
                if let old = self.meshURL { try? FileManager.default.removeItem(at: old.deletingLastPathComponent()) }
                self.meshURL = usdz; self.meshMatrix = m; self.meshVersion += 1
                self.meshInfo = "Model v\(build): \(used) of \(total) frames, \(pct)% aligned" + (fit.count == 2 ? String(format: ", drift %.0f cm", fit[1]) : "")
                self.previewStatus = self.meshInfo
            } else {
                self.previewStatus = "Model v\(build): \(pct)% aligned, but not yet matched to the phone's tracking, so it is not drawn."
            }
            if pct < 70 { self.hint = "Many frames did not line up. Slow down and aim at textured areas, not blank walls." }
            else if let d = self.driftCm, d > 10 { self.hint = "The path is drifting. Walk back to a place you already filmed and pan slowly over it to tighten the loop." }
            else { self.hint = "Looking good. Keep going." }
        }
    }
}

func readPLY(_ url: URL) -> [(SIMD3<Float>, SIMD3<Float>)] {
    guard let d = try? Data(contentsOf: url), let r = d.range(of: Data("end_header\n".utf8)) else { return [] }
    let n = d.prefix(r.lowerBound).split(separator: 10).compactMap { l -> Int? in
        let s = String(decoding: l, as: UTF8.self); return s.hasPrefix("element vertex ") ? Int(s.dropFirst(15)) : nil }.first ?? 0
    var out = [(SIMD3<Float>, SIMD3<Float>)](); out.reserveCapacity(n)
    d.withUnsafeBytes { raw in
        var o = r.upperBound
        for _ in 0..<n where o + 15 <= d.count {
            let x = raw.loadUnaligned(fromByteOffset: o, as: Float.self), y = raw.loadUnaligned(fromByteOffset: o + 4, as: Float.self), z = raw.loadUnaligned(fromByteOffset: o + 8, as: Float.self)
            let c = SIMD3(Float(raw[o + 12]), Float(raw[o + 13]), Float(raw[o + 14])) / 255
            out.append((SIMD3(x, y, z), c)); o += 15
        }
    }
    return out
}


/// Small RGBA copy of a JPEG for sampling colors and showing the latest view.
func thumbnail(_ jpeg: Data, maxSide: Int) -> (w: Int, h: Int, rgba: [UInt8], cg: CGImage?)? {
    guard let src = CGImageSourceCreateWithData(jpeg as CFData, nil),
          let cg = CGImageSourceCreateThumbnailAtIndex(src, 0, [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                                                 kCGImageSourceThumbnailMaxPixelSize: maxSide] as CFDictionary) else { return nil }
    let w = cg.width, h = cg.height
    var buf = [UInt8](repeating: 0, count: w * h * 4)
    guard let ctx = CGContext(data: &buf, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                              space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
    ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
    return (w, h, buf, cg)
}


/// Variance of a Laplacian on luminance (every 2nd pixel). Higher = sharper. Compare only within one scan.
func laplacianVariance(_ rgba: [UInt8], w: Int, h: Int) -> Float {
    guard w > 6, h > 6 else { return 0 }
    func lum(_ x: Int, _ y: Int) -> Float { let o = (y * w + x) * 4; return 0.299 * Float(rgba[o]) + 0.587 * Float(rgba[o + 1]) + 0.114 * Float(rgba[o + 2]) }
    var sum = 0.0, sum2 = 0.0, n = 0.0
    for y in stride(from: 2, to: h - 2, by: 2) { for x in stride(from: 2, to: w - 2, by: 2) {
        let l = Double(4 * lum(x, y) - lum(x - 1, y) - lum(x + 1, y) - lum(x, y - 1) - lum(x, y + 1))
        sum += l; sum2 += l * l; n += 1 } }
    let mean = sum / n
    return Float(sum2 / n - mean * mean)
}
