// Talks to usbmuxd (the service that makes iPhones appear over USB) so we can open a TCP connection to a
// port on a cable-connected iPhone. This is the mechanism iproxy / Xcode use. No extra software is needed.
import Foundation

enum USBMux {
    private static func unixSocket() -> Int32? {
        let fd = socket(AF_UNIX, SOCK_STREAM, 0); guard fd >= 0 else { return nil }
        var addr = sockaddr_un(); addr.sun_family = sa_family_t(AF_UNIX)
        let path = "/var/run/usbmuxd"
        let bytes = Array(path.utf8CString).map { UInt8(bitPattern: $0) }
        withUnsafeMutableBytes(of: &addr.sun_path) { $0.copyBytes(from: bytes) }
        let ok = withUnsafePointer(to: &addr) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
            Darwin.connect(fd, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) } }
        if ok != 0 { close(fd); return nil }
        return fd
    }
    private static func writeAll(_ fd: Int32, _ d: Data) -> Bool {
        var off = 0
        return d.withUnsafeBytes { raw in
            while off < d.count { let n = write(fd, raw.baseAddress! + off, d.count - off); if n <= 0 { return false }; off += n }
            return true }
    }
    static func readExact(_ fd: Int32, _ n: Int) -> Data? {
        var buf = Data(count: n); var off = 0
        let ok = buf.withUnsafeMutableBytes { raw -> Bool in
            while off < n { let r = read(fd, raw.baseAddress! + off, n - off); if r <= 0 { return false }; off += r }
            return true }
        return ok ? buf : nil
    }
    /// One request/reply on the plist protocol. Returns the socket (still open) and the reply.
    private static func call(_ msg: [String: Any]) -> (Int32, [String: Any])? {
        guard let fd = unixSocket(),
              var body = try? PropertyListSerialization.data(fromPropertyList: msg.merging(
                ["ClientVersionString": "RoomLive", "ProgName": "RoomLive"]) { a, _ in a }, format: .xml, options: 0)
        else { return nil }
        var head = Data()
        for v in [UInt32(16 + body.count), 1, 8, 1] { var le = v.littleEndian; head.append(Data(bytes: &le, count: 4)) }
        body.insert(contentsOf: head, at: 0)
        guard writeAll(fd, body), let h = readExact(fd, 16) else { close(fd); return nil }
        let total = Int(h.withUnsafeBytes { $0.load(fromByteOffset: 0, as: UInt32.self) }.littleEndian)
        guard total >= 16, let payload = readExact(fd, total - 16),
              let plist = try? PropertyListSerialization.propertyList(from: payload, options: [], format: nil) as? [String: Any]
        else { close(fd); return nil }
        return (fd, plist)
    }

    struct Device { var id: Int; var serial: String }
    static func listDevices() -> [Device] {
        guard let (fd, r) = call(["MessageType": "ListDevices"]) else { return [] }
        close(fd)
        return ((r["DeviceList"] as? [[String: Any]]) ?? []).compactMap { d in
            guard let id = d["DeviceID"] as? Int, let p = d["Properties"] as? [String: Any],
                  (p["ConnectionType"] as? String ?? "USB") == "USB" else { return nil }
            return Device(id: id, serial: p["SerialNumber"] as? String ?? "") }
    }
    /// Returns a socket that is now a raw TCP stream to `port` on the phone, or nil (not trusted / app not listening).
    static func connect(deviceID: Int, port: UInt16) -> Int32? {
        let nbo = Int(((port & 0xff) << 8) | (port >> 8))
        guard let (fd, r) = call(["MessageType": "Connect", "DeviceID": deviceID, "PortNumber": nbo]) else { return nil }
        if (r["Number"] as? Int) == 0 { return fd }
        close(fd); return nil
    }
}

/// Debug aid: connect straight to a TCP host:port (used by the mock phone in tools/test).
func tcpConnect(host: String, port: UInt16) -> Int32? {
    let fd = socket(AF_INET, SOCK_STREAM, 0); guard fd >= 0 else { return nil }
    var a = sockaddr_in(); a.sin_family = sa_family_t(AF_INET); a.sin_port = port.bigEndian
    inet_pton(AF_INET, host, &a.sin_addr)
    let ok = withUnsafePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { Darwin.connect(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) } }
    if ok != 0 { close(fd); return nil }
    return fd
}
