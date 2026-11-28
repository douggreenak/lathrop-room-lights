import SwiftUI
import ARKit
import SceneKit

/// Shows the camera feed of the shared ARSession (no 3D content).
struct CameraFeed: UIViewRepresentable {
    let session: ARSession
    func makeUIView(context: Context) -> ARSCNView {
        let v = ARSCNView(); v.session = session; v.automaticallyUpdatesLighting = false
        v.backgroundColor = .black   // do not touch scene.background: ARKit uses it to draw the camera feed
        return v
    }
    func updateUIView(_ v: ARSCNView, context: Context) {}
}

struct ContentView: View {
    @StateObject private var model = CaptureModel()
    @State private var sharing = false

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            CameraFeed(session: model.session).ignoresSafeArea()
            VStack(spacing: 10) {
                HStack {
                    Label(model.hasLiDAR ? "LiDAR depth on" : "Camera + motion only", systemImage: model.hasLiDAR ? "dot.radiowaves.left.and.right" : "camera")
                    if model.macConnected { Image(systemName: "cable.connector").foregroundStyle(.teal) }
                    Spacer()
                    Text("\(model.frameCount) frames").monospacedDigit()
                }
                .font(.footnote.weight(.medium))
                .padding(10).background(.ultraThinMaterial, in: Capsule())

                if model.macConnected && !model.macBacklog.isEmpty {
                    Text("Keep the cable plugged in: \(model.macBacklog)").font(.footnote)
                        .padding(8).background(.ultraThinMaterial, in: Capsule())
                }
                if model.recording && model.tooFast {
                    Text("Slow down").font(.headline).padding(.horizontal, 16).padding(.vertical, 8)
                        .background(Color.orange, in: Capsule()).foregroundStyle(.black)
                }
                Spacer()
                CoverageGrid(seen: model.coverage).frame(height: 78)
                Text(model.status).font(.footnote).multilineTextAlignment(.center)
                    .padding(10).background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 14))
                controls
            }
            .padding()
        }
        .onAppear { model.startPreview(); UIApplication.shared.isIdleTimerDisabled = true }
        .sheet(isPresented: $sharing) { if let u = model.lastExport { ShareSheet(items: [u]) } }
    }

    @ViewBuilder private var controls: some View {
        if model.recording {
            Button { model.stop() } label: { Label("Stop and save", systemImage: "stop.fill").frame(maxWidth: .infinity) }
                .buttonStyle(.borderedProminent).tint(.red).controlSize(.large)
        } else {
            HStack {
                Button { model.start() } label: { Label("Start", systemImage: "record.circle").frame(maxWidth: .infinity) }
                    .buttonStyle(.borderedProminent).controlSize(.large).disabled(!model.supported)
                Menu {
                    ForEach(model.scans.filter { $0.canResume }) { sc in Button("\(sc.name) (\(sc.frames) frames)") { model.resume(sc) } }
                    if !model.scans.contains(where: { $0.canResume }) { Text("No earlier scan with a saved room map") }
                } label: { Label("Add to scan", systemImage: "plus.circle").frame(maxWidth: .infinity) }
                    .buttonStyle(.bordered).controlSize(.large).disabled(!model.supported)
                if model.lastExport != nil {
                    Button { sharing = true } label: { Label("Share", systemImage: "square.and.arrow.up").frame(maxWidth: .infinity) }
                        .buttonStyle(.bordered).controlSize(.large)
                }
            }
        }
    }
}

/// Which directions you have filmed. Rows: ceiling / walls / floor. Columns: compass directions around you.
struct CoverageGrid: View {
    let seen: Set<Int>
    var body: some View {
        VStack(spacing: 3) {
            ForEach([2, 1, 0], id: \.self) { row in
                HStack(spacing: 3) {
                    ForEach(0..<CaptureModel.yawCells, id: \.self) { col in
                        RoundedRectangle(cornerRadius: 3)
                            .fill(seen.contains(row * CaptureModel.yawCells + col) ? Color.teal : Color.white.opacity(0.18))
                    }
                }
            }
        }
        .padding(6).background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 10))
    }
}

struct ShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    func makeUIViewController(context: Context) -> UIActivityViewController { UIActivityViewController(activityItems: items, applicationActivities: nil) }
    func updateUIViewController(_ c: UIActivityViewController, context: Context) {}
}
