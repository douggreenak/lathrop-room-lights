// Reading a Room Capture folder (made by the iPhone app in tools/ios/RoomCapture) and using it with Object Capture.
//   - frames become PhotogrammetrySamples, with the LiDAR depth map attached when the phone had one
//   - after reconstruction, Object Capture's camera positions are fitted to ARKit's (real meters, y up)
//     so the model comes out to scale and upright.
import Foundation
import CoreImage
import CoreVideo
import RealityKit
import simd

struct CapFrame: Codable { var id: Int; var image: String; var depth: String?; var depthWidth: Int?; var depthHeight: Int?
                           var transform: [Float]; var intrinsics: [Float] }
struct CapMeta: Codable { var version: Int; var device: String; var hasLiDAR: Bool; var imageWidth: Int; var imageHeight: Int; var frames: [CapFrame] }

func loadCapture(_ dir: URL) -> CapMeta? {
    guard let d = try? Data(contentsOf: dir.appendingPathComponent("meta.json")) else { return nil }
    guard var m = try? JSONDecoder().decode(CapMeta.self, from: d) else { return nil }
    // A capture where almost every frame has LiDAR depth must not contain frames with missing or entirely empty depth:
    // Object Capture crashed (SIGSEGV in a buffer clear during reconstruction, ~28%) on such a capture.
    func hasDepth(_ f: CapFrame) -> Bool {
        guard let dn = f.depth, let w = f.depthWidth, let h = f.depthHeight,
              let attrs = try? FileManager.default.attributesOfItem(atPath: dir.appendingPathComponent(dn).path),
              (attrs[.size] as? Int) == w * h * 4 else { return false }
        return true
    }
    // Fraction of pixels with a usable depth. Fast motion leaves some frames with a depth map that is entirely empty.
    func validFraction(_ f: CapFrame) -> Double {
        guard let dn = f.depth, let raw = try? Data(contentsOf: dir.appendingPathComponent(dn)), raw.count >= 4 else { return 0 }
        let n = raw.count / 4
        let ok = raw.withUnsafeBytes { (b: UnsafeRawBufferPointer) -> Int in
            let p = b.bindMemory(to: Float.self); var c = 0
            for i in 0..<n where p[i].isFinite && p[i] > 0.05 { c += 1 }
            return c
        }
        return Double(ok) / Double(n)
    }
    let usable = m.frames.filter { hasDepth($0) && validFraction($0) >= 0.05 }
    if usable.count >= m.frames.count * 8 / 10, usable.count < m.frames.count {
        let dropped = m.frames.filter { f in !usable.contains { $0.id == f.id } }.map { $0.id }
        print("Dropping \(dropped.count) frame(s) whose LiDAR depth is missing or empty (the rest have it): \(dropped.map(String.init).joined(separator: ", "))")
        m.frames = usable
    }
    return m
}

private let ciContext = CIContext()

/// Builds samples one at a time as Object Capture asks for them, so 300 full-size frames are never in memory at once.
func captureSamples(_ meta: CapMeta, dir: URL) -> AnySequence<PhotogrammetrySample> {
    AnySequence(meta.frames.lazy.compactMap { f -> PhotogrammetrySample? in
        guard let img = CIImage(contentsOf: dir.appendingPathComponent(f.image)) else { return nil }
        var pb: CVPixelBuffer?
        CVPixelBufferCreate(nil, Int(img.extent.width), Int(img.extent.height), kCVPixelFormatType_32BGRA,
                            [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary, &pb)
        guard let buf = pb else { return nil }
        ciContext.render(img, to: buf)
        var s = PhotogrammetrySample(id: f.id, image: buf)
        if ProcessInfo.processInfo.environment["ROOMSCAN_NODEPTH"] == nil, let dn = f.depth, let w = f.depthWidth, let h = f.depthHeight,
           let raw = try? Data(contentsOf: dir.appendingPathComponent(dn)), raw.count == w * h * 4 {
            var dpb: CVPixelBuffer?
            CVPixelBufferCreate(nil, w, h, kCVPixelFormatType_DepthFloat32, nil, &dpb)
            if let db = dpb {
                CVPixelBufferLockBaseAddress(db, [])
                let stride = CVPixelBufferGetBytesPerRow(db)
                let base = CVPixelBufferGetBaseAddress(db)!
                raw.withUnsafeBytes { (src: UnsafeRawBufferPointer) in
                    let sp = src.bindMemory(to: Float.self)
                    for y in 0..<h {
                        let row = (base + y * stride).assumingMemoryBound(to: Float.self)
                        for x in 0..<w {
                            // Only plausible LiDAR readings go to Object Capture. Zeros, infinities and far outliers (seen: exact 0 and 24 m)
                            // are replaced by NaN, "no data", which is what a depth map from a good capture uses.
                            let v = sp[y * w + x]
                            row[x] = (v.isFinite && v > 0.05 && v < 15) ? v : Float.nan
                        }
                    }
                }
                CVPixelBufferUnlockBaseAddress(db, [])
                s.depthDataMap = db
            }
        }
        return s
    })
}

struct Similarity { var scale: Double; var R: simd_double3x3; var t: SIMD3<Double>; var rmsMeters: Double; var used: Int
    func apply(_ p: SIMD3<Double>) -> SIMD3<Double> { scale * (R * p) + t } }

/// Least-squares scale + rotation + shift taking `from` points onto `to` points (Umeyama), refit once without outliers.
func fitSimilarity(from: [SIMD3<Double>], to: [SIMD3<Double>]) -> Similarity? {
    guard from.count == to.count, from.count >= 6 else { return nil }
    func fit(_ idx: [Int]) -> Similarity? {
        let n = Double(idx.count)
        let mx = idx.reduce(SIMD3<Double>(), { $0 + from[$1] }) / n
        let my = idx.reduce(SIMD3<Double>(), { $0 + to[$1] }) / n
        var S = simd_double3x3(0), varX = 0.0
        for i in idx {
            let x = from[i] - mx, y = to[i] - my
            S += simd_double3x3(columns: (y * x.x, y * x.y, y * x.z))       // y x^T
            varX += simd_length_squared(x)
        }
        S = S * (1 / n); varX /= n
        guard varX > 1e-12, abs(S.determinant) > 1e-12 else { return nil }
        // Rotation = orthogonal part of S (polar decomposition by Newton iteration).
        var R = S
        for _ in 0..<60 { R = 0.5 * (R + R.inverse.transpose) }
        guard R.determinant > 0 else { return nil }                          // a mirrored fit means the paths do not match
        let trace = (R.transpose * S)
        let scale = (trace[0][0] + trace[1][1] + trace[2][2]) / varX
        let t = my - scale * (R * mx)
        var sq = 0.0
        for i in idx { sq += simd_length_squared(scale * (R * from[i]) + t - to[i]) }
        return Similarity(scale: scale, R: R, t: t, rmsMeters: (sq / n).squareRoot(), used: idx.count)
    }
    guard let first = fit(Array(0..<from.count)) else { return nil }
    let res = (0..<from.count).map { simd_length(first.apply(from[$0]) - to[$0]) }
    let med = res.sorted()[res.count / 2]
    let keep = (0..<from.count).filter { res[$0] <= max(3 * med, 0.02) }
    return (keep.count >= 6 ? fit(keep) : nil) ?? first
}

func arkitPosition(_ f: CapFrame) -> SIMD3<Double> { SIMD3(Double(f.transform[12]), Double(f.transform[13]), Double(f.transform[14])) }
