// Sends keyframes to the Mac while you capture. The Mac reaches this port through the USB cable
// (usbmuxd forwards a connection to a port on the phone), so no Wi-Fi is needed.
//
// Two tiers, so the live view never waits behind big files:
//   live  : small preview photo + pose + depth + tracked points. Sent at once, ahead of everything else.
//   bulk  : the full-size photo. Sent one at a time whenever nothing live is waiting.
//
// Wire format, both directions big-endian:   [u32 length][u8 type][payload]   (length counts type + payload)
//   phone -> Mac
//     1  hello   JSON {scan, device, hasLiDAR, imageWidth, imageHeight}
//     2  live    [u32 jsonLen][json WireFrame][small jpeg][depth f32][points f32 xyz...]
//     3  full    [u32 frame id][full-size jpeg]
//   Mac -> phone
//     5  have    JSON {scan, have:[frame ids the Mac already holds completely]}
import Foundation
import Network

struct WireFrame: Codable {
    var frame: FrameMeta
    var jpegBytes: Int
    var depthBytes: Int
    var pointBytes: Int
}

final class Streamer {
    static let port: UInt16 = 5760
    var onClient: ((Bool) -> Void)?
    var onMessage: ((UInt8, Data) -> Void)?
    var onBacklog: ((Int, Int) -> Void)?                    // (live waiting, full-size waiting)

    private var listener: NWListener?
    private var conn: NWConnection?
    private let q = DispatchQueue(label: "streamer.net")
    private let cond = NSCondition()                         // guards everything below
    private var live: [(UInt8, Data)] = []
    private var bulk: [(id: Int, load: () -> Data?)] = []
    private var _connected = false
    private var thread: Thread?
    var connected: Bool { cond.lock(); defer { cond.unlock() }; return _connected }

    func start() {
        guard let l = try? NWListener(using: .tcp, on: NWEndpoint.Port(rawValue: Self.port)!) else { return }
        l.newConnectionHandler = { [weak self] c in self?.accept(c) }
        l.start(queue: q)
        listener = l
        let t = Thread { [weak self] in self?.senderLoop() }
        t.qualityOfService = .userInitiated; t.start(); thread = t
    }

    private func accept(_ c: NWConnection) {
        conn?.cancel(); conn = c
        c.stateUpdateHandler = { [weak self, weak c] st in
            guard let self = self, let c = c else { return }
            switch st {
            case .ready:
                self.cond.lock(); self._connected = true; self.live = []; self.bulk = []; self.cond.unlock()
                self.receiveLoop(c); self.onClient?(true)
            case .failed, .cancelled:
                if self.conn === c {
                    self.conn = nil
                    self.cond.lock(); self._connected = false; self.live = []; self.bulk = []; self.cond.unlock()
                    self.onClient?(false)
                }
            default: break
            }
        }
        c.start(queue: q)
    }

    // MARK: queues
    func sendLive(_ type: UInt8, _ payload: Data) {
        cond.lock(); live.append((type, payload)); cond.signal(); cond.unlock(); reportBacklog()
    }
    /// The full-size photo is read from disk only when its turn comes, so waiting frames cost no memory.
    func enqueueBulk(id: Int, load: @escaping () -> Data?) {
        cond.lock(); bulk.append((id, load)); cond.signal(); cond.unlock(); reportBacklog()
    }
    private func reportBacklog() {
        cond.lock(); let a = live.count, b = bulk.count; cond.unlock(); onBacklog?(a, b)
    }

    private func senderLoop() {
        while true {
            cond.lock()
            while live.isEmpty && bulk.isEmpty { cond.wait() }
            var item: (UInt8, Data)?
            if !live.isEmpty { item = live.removeFirst() }
            else {
                let b = bulk.removeFirst()
                cond.unlock()
                if let jpeg = b.load() {
                    var idBE = UInt32(b.id).bigEndian
                    var d = Data(bytes: &idBE, count: 4); d.append(jpeg)
                    sendSync(3, d)
                }
                reportBacklog()
                continue
            }
            cond.unlock()
            if let (t, p) = item { sendSync(t, p) }
            reportBacklog()
        }
    }

    private func sendSync(_ type: UInt8, _ payload: Data) {
        guard let c = conn else { return }
        var len = UInt32(payload.count + 1).bigEndian
        var d = Data(bytes: &len, count: 4); d.append(type); d.append(payload)
        let sem = DispatchSemaphore(value: 0)
        c.send(content: d, completion: .contentProcessed { _ in sem.signal() })
        _ = sem.wait(timeout: .now() + 30)
    }

    // MARK: messages from the Mac
    private func receiveLoop(_ c: NWConnection) {
        c.receive(minimumIncompleteLength: 5, maximumLength: 5) { [weak self] head, _, _, err in
            guard let self = self, err == nil, let head = head, head.count == 5 else { return }
            let len = Int(head.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }.bigEndian) - 1
            let type = head[4]
            if len <= 0 { self.receiveLoop(c); return }
            c.receive(minimumIncompleteLength: len, maximumLength: len) { [weak self] body, _, _, err in
                guard let self = self, err == nil, let body = body else { return }
                self.onMessage?(type, body); self.receiveLoop(c)
            }
        }
    }
}

func wirePayload(_ w: WireFrame, jpeg: Data, depth: Data?, points: Data?) -> Data {
    let json = (try? JSONEncoder().encode(w)) ?? Data()
    var len = UInt32(json.count).bigEndian
    var d = Data(bytes: &len, count: 4); d.append(json); d.append(jpeg)
    if let depth = depth { d.append(depth) }
    if let points = points { d.append(points) }
    return d
}
