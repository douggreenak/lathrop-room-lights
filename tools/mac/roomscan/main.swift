// roomscan: photos of a room -> textured 3D model (Apple Object Capture) -> colored point cloud (PLY).
//
//   roomscan <frames-dir> <out-dir> [detail] [points]
//     detail: preview | reduced | medium | full (default) | raw
//     points: how many colored points to sample from the model surface (default 1200000)
//
// Writes <out-dir>/model.usdz (the textured mesh, opens in Quick Look) and <out-dir>/room.ply.
// Needs macOS 12+ and, for Object Capture, an Apple Silicon Mac or an Intel Mac with a GPU that has 4 GB+.
// Normally run for you by scan_room.py. Build by hand: swiftc -O main.swift -o roomscan
import Foundation
import RealityKit
import ModelIO
import simd

func fail(_ msg: String, _ code: Int32 = 1) -> Never {
    FileHandle.standardError.write(Data((msg + "\n").utf8)); exit(code)
}

let args = CommandLine.arguments
guard args.count >= 3 else { fail("usage: roomscan <frames-dir> <out-dir> [detail] [points]", 2) }
let framesDir = URL(fileURLWithPath: args[1], isDirectory: true)
let outDir = URL(fileURLWithPath: args[2], isDirectory: true)
let detailName = args.count > 3 ? args[3] : "full"
let wantedPoints = args.count > 4 ? (Int(args[4]) ?? 1_200_000) : 1_200_000
try? FileManager.default.createDirectory(at: outDir, withIntermediateDirectories: true)
let usdz = outDir.appendingPathComponent("model.usdz")
let plyURL = outDir.appendingPathComponent("room.ply")

// ---------------------------------------------------------------- step 1: Object Capture
guard PhotogrammetrySession.isSupported else {
    fail("This Mac cannot run Object Capture (needs macOS 12+ and an Apple Silicon Mac, or an Intel Mac with a 4 GB+ GPU).", 3)
}
let detail: PhotogrammetrySession.Request.Detail
switch detailName {
case "preview": detail = .preview
case "reduced": detail = .reduced
case "medium": detail = .medium
case "raw": detail = .raw
default: detail = .full
}

var config = PhotogrammetrySession.Configuration()
config.sampleOrdering = .sequential          // frames come from one continuous video
config.featureSensitivity = .high            // rooms have big plain walls; look harder for detail
config.isObjectMaskingEnabled = false        // a room is not a single object on a table

let session: PhotogrammetrySession
do { session = try PhotogrammetrySession(input: framesDir, configuration: config) }
catch { fail("Could not start Object Capture: \(error)") }

var captureOK = false
let done = DispatchSemaphore(value: 0)
Task {
    do {
        for try await out in session.outputs {
            switch out {
            case .requestProgress(_, let f):
                print(String(format: "  Object Capture: %3.0f%%", f * 100)); fflush(stdout)
            case .requestComplete:
                captureOK = true
            case .requestError(_, let e):
                FileHandle.standardError.write(Data("Object Capture failed: \(e)\n".utf8))
                done.signal(); return
            case .invalidSample(let id, let reason):
                print("  skipped frame \(id): \(reason)")
            case .processingComplete:
                done.signal(); return
            case .processingCancelled:
                done.signal(); return
            default: break
            }
        }
    } catch {
        FileHandle.standardError.write(Data("Object Capture failed: \(error)\n".utf8))
    }
    done.signal()
}
do { try session.process(requests: [.modelFile(url: usdz, detail: detail)]) }
catch { fail("Could not start the reconstruction: \(error)") }
// Keep the main run loop turning while waiting: Object Capture reports back through it.
while done.wait(timeout: .now() + 0.2) == .timedOut { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.1)) }
guard captureOK, FileManager.default.fileExists(atPath: usdz.path) else {
    fail("Object Capture did not produce a model. Film again: slower, more overlap, steady light, no blank-wall-only views.")
}
print("Model saved: \(usdz.path)")

// ---------------------------------------------------------------- step 2: sample colored points from the mesh
struct Tri { var a: SIMD3<Float>, b: SIMD3<Float>, c: SIMD3<Float>
             var ua: SIMD2<Float>, ub: SIMD2<Float>, uc: SIMD2<Float>
             var mat: Int }
struct Tex { var w: Int, h: Int, ch: Int, data: Data }
var textures: [Tex?] = []                     // one per material slot
var flat: [SIMD3<Float>] = []                 // flat color per material slot (0..1)
var tris: [Tri] = []

let asset = MDLAsset(url: usdz)
asset.loadTextures()
let meshes = asset.childObjects(of: MDLMesh.self).compactMap { $0 as? MDLMesh }
if meshes.isEmpty { fail("The model has no mesh in it.") }

func worldMatrix(_ obj: MDLObject) -> float4x4 {
    var m = matrix_identity_float4x4
    var o: MDLObject? = obj
    while let x = o { if let t = x.transform { m = t.matrix * m }; o = x.parent }
    return m
}

for mesh in meshes {
    let M = worldMatrix(mesh)
    guard let pa = mesh.vertexAttributeData(forAttributeNamed: MDLVertexAttributePosition, as: .float3) else { continue }
    let uva = mesh.vertexAttributeData(forAttributeNamed: MDLVertexAttributeTextureCoordinate, as: .float2)
    func pos(_ i: Int) -> SIMD3<Float> {
        let p = (pa.dataStart + i * pa.stride).assumingMemoryBound(to: Float.self)
        let v = M * SIMD4<Float>(p[0], p[1], p[2], 1); return SIMD3<Float>(v.x, v.y, v.z)
    }
    func uv(_ i: Int) -> SIMD2<Float> {
        guard let u = uva else { return SIMD2<Float>(0, 0) }
        let p = (u.dataStart + i * u.stride).assumingMemoryBound(to: Float.self)
        return SIMD2<Float>(p[0], p[1])
    }
    for sub in ((mesh.submeshes as? [MDLSubmesh]) ?? []) {
        guard sub.geometryType == .triangles else { continue }
        // material -> texture or flat color
        var tex: Tex? = nil; var color = SIMD3<Float>(0.7, 0.7, 0.7)
        if let prop = sub.material?.property(with: .baseColor) {
            if prop.type == .texture, let t = prop.textureSamplerValue?.texture, let d = t.texelDataWithTopLeftOrigin(), t.channelCount >= 3 {
                tex = Tex(w: Int(t.dimensions.x), h: Int(t.dimensions.y), ch: t.channelCount, data: d)
            } else if prop.type == .float3 { color = prop.float3Value }
            else if prop.type == .color, let c = prop.color?.components, c.count >= 3 { color = SIMD3<Float>(Float(c[0]), Float(c[1]), Float(c[2])) }
        }
        let slot = textures.count; textures.append(tex); flat.append(color)
        let ib = sub.indexBuffer(asIndexType: .uInt32)
        let idx = ib.map().bytes.assumingMemoryBound(to: UInt32.self)
        for t in 0..<(sub.indexCount / 3) {
            let i0 = Int(idx[t * 3]), i1 = Int(idx[t * 3 + 1]), i2 = Int(idx[t * 3 + 2])
            tris.append(Tri(a: pos(i0), b: pos(i1), c: pos(i2), ua: uv(i0), ub: uv(i1), uc: uv(i2), mat: slot))
        }
    }
}
if tris.isEmpty { fail("Could not read any triangles from the model.") }

func area(_ t: Tri) -> Float { simd_length(simd_cross(t.b - t.a, t.c - t.a)) * 0.5 }
var cum = [Double](); cum.reserveCapacity(tris.count)
var total = 0.0
for t in tris { total += Double(area(t)); cum.append(total) }
if !(total > 0) { fail("The model has no surface area.") }

func colorAt(_ t: Tri, _ u: Float, _ v: Float) -> (UInt8, UInt8, UInt8) {
    if let tx = textures[t.mat] {
        let x = min(tx.w - 1, max(0, Int(u * Float(tx.w))))
        let y = min(tx.h - 1, max(0, Int((1 - v) * Float(tx.h))))   // USD v runs bottom-up; texel data is top-down
        let o = (y * tx.w + x) * tx.ch
        if o + 2 < tx.data.count { return (tx.data[o], tx.data[o + 1], tx.data[o + 2]) }
    }
    let f = flat[t.mat]
    func b(_ x: Float) -> UInt8 { UInt8(max(0, min(255, x * 255))) }
    return (b(f.x), b(f.y), b(f.z))
}

var rng = SystemRandomNumberGenerator()
var body = Data(); body.reserveCapacity(wantedPoints * 15)
var written = 0
func put<T>(_ v: T) { withUnsafeBytes(of: v) { body.append(contentsOf: $0) } }
for _ in 0..<wantedPoints {
    let r = Double.random(in: 0..<total, using: &rng)
    var lo = 0, hi = cum.count - 1
    while lo < hi { let mid = (lo + hi) / 2; if cum[mid] < r { lo = mid + 1 } else { hi = mid } }
    let t = tris[lo]
    var s = Float.random(in: 0..<1, using: &rng), q = Float.random(in: 0..<1, using: &rng)
    if s + q > 1 { s = 1 - s; q = 1 - q }
    let w0 = 1 - s - q
    let p = t.a * w0 + t.b * s + t.c * q
    let uvv = t.ua * w0 + t.ub * s + t.uc * q
    let (cr, cg, cb) = colorAt(t, uvv.x, uvv.y)
    put(p.x); put(p.y); put(p.z); put(cr); put(cg); put(cb)
    written += 1
}
let header = "ply\nformat binary_little_endian 1.0\nelement vertex \(written)\nproperty float x\nproperty float y\nproperty float z\nproperty uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n"
var file = Data(header.utf8); file.append(body)
do { try file.write(to: plyURL) } catch { fail("Could not write room.ply: \(error)") }
print("Point cloud saved: \(plyURL.path) (\(written) points from \(tris.count) triangles)")
