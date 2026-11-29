// Frame selection for roomscan, using Apple's Vision framework (image feature prints run on the Neural Engine).
//
// Input: a folder of densely sampled video frames (cand_00001.jpg ...), in video order.
// Output: a folder with the chosen frames, renumbered 00001.jpg ... in order.
//
// Why: a handheld walk-through has slow stretches (dozens of near-identical frames) and quick pans (big gaps).
// Even-in-time sampling over-represents the first and starves the second, and Object Capture then fails to align
// across the gaps. Here each frame gets
//   - a sharpness score (variance of a Laplacian on a small gray copy),
//   - an exposure check (reject frames that are mostly blown out or crushed),
//   - a Vision feature print, a learned embedding where distance tracks how different the view is.
// Frames are then picked so the *view change* between neighbours is even, and within each step the sharpest wins.
import Foundation
import Vision
import ImageIO
import CoreGraphics
import Accelerate

struct FrameInfo { var url: URL; var sharp: Float; var exposureOK: Bool; var print: VNFeaturePrintObservation? }

private func smallGray(_ url: URL, side: Int = 256) -> (pixels: [Float], cg: CGImage)? {
    guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else { return nil }
    let opts: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                 kCGImageSourceThumbnailMaxPixelSize: 1024,
                                 kCGImageSourceCreateThumbnailWithTransform: true]
    guard let cg = CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary) else { return nil }
    let w = side, h = side * cg.height / max(1, cg.width)
    var buf = [UInt8](repeating: 0, count: w * h)
    guard let ctx = CGContext(data: &buf, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w,
                              space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue) else { return nil }
    ctx.interpolationQuality = .medium
    ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
    return (buf.map { Float($0) }, cg)
}

/// Variance of a 3x3 Laplacian. Higher = sharper. Only comparable between frames of the same video.
private func laplacianVariance(_ g: [Float], w: Int) -> Float {
    let h = g.count / w
    guard w > 2, h > 2 else { return 0 }
    var sum: Double = 0, sum2: Double = 0, n = 0.0
    for y in 1..<(h - 1) {
        for x in 1..<(w - 1) {
            let i = y * w + x
            let l = Double(4 * g[i] - g[i - 1] - g[i + 1] - g[i - w] - g[i + w])
            sum += l; sum2 += l * l; n += 1
        }
    }
    let mean = sum / n
    return Float(sum2 / n - mean * mean)
}

private func exposureOK(_ g: [Float]) -> Bool {
    var dark = 0, bright = 0
    for v in g { if v < 12 { dark += 1 } else if v > 243 { bright += 1 } }
    let n = Float(g.count)
    return Float(dark) / n < 0.35 && Float(bright) / n < 0.25
}

/// Same as selectFrames but just returns the chosen frames (used to thin an iPhone capture, where the files stay in place).
func chooseFrames(candidates dir: URL, target: Int) throws -> [FrameInfo] {
    let fm = FileManager.default
    let files = try fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)
        .filter { $0.pathExtension.lowercased() == "jpg" }
        .sorted { $0.lastPathComponent < $1.lastPathComponent }
    guard !files.isEmpty else { return [] }

    // Score everything in parallel; the feature print request is what lands on the Neural Engine.
    var infos = [FrameInfo?](repeating: nil, count: files.count)
    let lock = NSLock()
    var done = 0
    DispatchQueue.concurrentPerform(iterations: files.count) { i in
        autoreleasepool {
            guard let (g, cg) = smallGray(files[i]) else { return }
            let w = 256
            var info = FrameInfo(url: files[i], sharp: laplacianVariance(g, w: w), exposureOK: exposureOK(g), print: nil)
            let req = VNGenerateImageFeaturePrintRequest()
            req.imageCropAndScaleOption = .scaleFill          // use the whole frame, do not crop the edges away
            let handler = VNImageRequestHandler(cgImage: cg, options: [:])
            if (try? handler.perform([req])) != nil { info.print = req.results?.first as? VNFeaturePrintObservation }
            lock.lock(); infos[i] = info; done += 1
            if done % 25 == 0 || done == files.count { print("  scoring frames: \(done)/\(files.count)"); fflush(stdout) }
            lock.unlock()
        }
    }
    let all = infos.compactMap { $0 }
    let usable = all.filter { $0.exposureOK && $0.print != nil }
    let pool = usable.count >= 20 ? usable : all          // never throw everything away over exposure
    if pool.count <= target { return pool }

    // Reject the blurriest 15%: handheld shake. (Relative to this video, so it works for any phone.)
    let sortedSharp = pool.map { $0.sharp }.sorted()
    let cut = sortedSharp[Int(Float(sortedSharp.count) * 0.15)]
    let crisp = pool.filter { $0.sharp >= cut }

    // Distance between consecutive crisp frames = how far the view moved.
    func dist(_ a: FrameInfo, _ b: FrameInfo) -> Float {
        guard let pa = a.print, let pb = b.print else { return 0 }
        var d: Float = 0
        _ = try? pa.computeDistance(&d, to: pb)
        return d
    }
    var cumulative = [Float](repeating: 0, count: crisp.count)
    for i in 1..<crisp.count { cumulative[i] = cumulative[i - 1] + dist(crisp[i - 1], crisp[i]) }
    let total = cumulative.last ?? 0
    guard total > 0 else { return Array(crisp.prefix(target)) }

    // Cut the path into `target` equal pieces of view change; keep the sharpest frame of each piece.
    var picked: [FrameInfo] = []
    var lo = 0
    for k in 1...target {
        let limit = total * Float(k) / Float(target)
        var hi = lo
        while hi < crisp.count - 1 && cumulative[hi] < limit { hi += 1 }
        if k == target { hi = crisp.count - 1 }
        if hi >= lo, let best = crisp[lo...hi].max(by: { $0.sharp < $1.sharp }) {
            if picked.last?.url != best.url { picked.append(best) }
        }
        lo = min(hi + 1, crisp.count - 1)
    }
    return picked
}

func selectFrames(candidates dir: URL, into outDir: URL, target: Int) throws -> Int {
    try write(try chooseFrames(candidates: dir, target: target), to: outDir)
}

private func write(_ frames: [FrameInfo], to outDir: URL) throws -> Int {
    let fm = FileManager.default
    try? fm.removeItem(at: outDir)
    try fm.createDirectory(at: outDir, withIntermediateDirectories: true)
    for (i, f) in frames.enumerated() {
        try fm.copyItem(at: f.url, to: outDir.appendingPathComponent(String(format: "%05d.jpg", i + 1)))
    }
    return frames.count
}
