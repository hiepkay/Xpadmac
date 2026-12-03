//
//  The app's motion path without a pad: MotionReader, fed what the driver's
//  property would say, and DSUServer, asked by a UDP client of this process,
//  on 127.0.0.1 and a port macOS picks (never 26760).
//
//  SPDX-License-Identifier: GPL-3.0-or-later
//

import Darwin
import Dispatch
import Foundation

@main
enum DSUServerTest {
    static var checks = 0
    static var failures = 0

    static func check(_ condition: Bool, _ what: String, line: Int = #line) {
        checks += 1
        if !condition {
            failures += 1
            print("test_dsu_server.swift:\(line): \(what)")
        }
    }

    /// Requests as Eden sends them (client id 0x11223344), from an independent encoder.
    static let listPorts = bytes("44535543e9030c006ac4742c44332211010010000400000000010203")
    static let subscribe = bytes("44535543e9030c006f415d7544332211020010000000000000000000")

    static func bytes(_ hex: String) -> [UInt8] {
        stride(from: 0, to: hex.count, by: 2).map { i in
            UInt8(hex.dropFirst(i).prefix(2), radix: 16)!
        }
    }

    static func main() {
        let queue = DispatchQueue(label: "test")
        let server = DSUServer(queue: queue)
        let reader = MotionReader(queue: queue, onPad: { server.pad = $0 }, onSample: { server.send($0, at: $1) },
                                  onEnd: { server.end() })
        check(queue.sync { openError(server, 0) } == nil, "open")
        let port = queue.sync { server.port }
        check(port != 0 && port != UInt16(DSU_PORT), "a port of its own")

        let client = Client(port: port)
        client.send(listPorts)
        var answers = (0..<4).map { _ in client.receive() }
        check(answers.allSatisfy { $0.count == 32 && $0[21] == 0 }, "four slots, no pad")
        check(answers.map { $0.count > 20 ? Int($0[20]) : -1 } == [0, 1, 2, 3], "the slots asked for, in order")

        // Closed session: there is a pad, and no data.
        var frame = property(seq: 5, on: false)
        queue.sync { reader.update(frame, now: 0) }
        client.send(listPorts)
        answers = (0..<4).map { _ in client.receive() }
        check(answers.map { $0.count > 21 ? Int($0[21]) : -1 } == [2, 0, 0, 0], "a pad in slot 0")
        client.send(subscribe)
        client.send(Array(subscribe.dropLast()))        // cut short: ignored
        check(client.receive(wait: 100).isEmpty, "no data while the session is closed")
        check(queue.sync { server.clientCount } == 1, "one client")

        // Open: the first value may be an old one, each new one is a packet.
        let ms: UInt64 = 1_000_000
        frame = property(seq: 5, on: true)
        queue.sync { reader.update(frame, now: 1000 * ms) }
        check(client.receive(wait: 50).isEmpty, "a value that did not change is not sent")
        var lastTime: UInt64 = 0
        for n in 1...3 {
            let seq = UInt32(5 + n)
            queue.sync {
                reader.update(property(seq: seq, on: true), now: (1000 + 16 * UInt64(n)) * ms)
                reader.update(property(seq: seq, on: true), now: (1004 + 16 * UInt64(n)) * ms)
            }
            let data = client.receive()
            check(data.count == 100 && number(data, 32) == UInt32(n), "packet \(n)")
            let time = data.count == 100 ? UInt64(number(data, 68)) | UInt64(number(data, 72)) << 32 : 0
            check(time > lastTime, "its time grows")
            lastTime = time
            check(value(data, 80) == -1 && value(data, 88) == 10, "flat, pitching at 10 deg/s")
        }
        check(client.receive(wait: 50).isEmpty, "one packet per frame")
        check(queue.sync { reader.isFlowing && reader.missed == 0 }, "flowing")

        // Another client has its own numbers; a lost frame is counted.
        let second = Client(port: port)
        second.send(subscribe)
        check(second.receive(wait: 50).isEmpty, "nothing until the next frame")
        queue.sync { reader.update(property(seq: 10, on: true), now: 1064 * ms) }
        check(number(client.receive(), 32) == 4 && number(second.receive(), 32) == 1, "numbers per client")
        check(queue.sync { reader.missed } == 1, "a missed frame")

        // Frames stop while the property still says "on": three packets that
        // say "not turning", then nothing.
        queue.sync { reader.update(property(seq: 10, on: true), now: (1064 + 249) * ms) }
        check(client.receive(wait: 50).isEmpty, "not stale yet")
        queue.sync {
            for t in [250, 254, 750, 1250] as [UInt64] { reader.update(property(seq: 10, on: true), now: (1064 + t) * ms) }
        }
        for n in 5...7 {
            let data = client.receive()
            check(number(data, 32) == UInt32(n) && value(data, 88) == 0 && value(data, 80) == -1, "still \(n)")
        }
        check(client.receive(wait: 100).isEmpty, "stale: no data")
        check(queue.sync { !reader.isFlowing }, "stale")

        // It goes on; the accelerometer's offset is taken off once, and kept.
        queue.sync { reader.setFlat() }
        check(queue.sync { reader.accelOffset } == SIMD3(), "no offset from a frame that is old")
        var tilted = property(seq: 11, on: true)
        tilted.accel = (-0.25, 1.5, 0.75)
        queue.sync { reader.update(tilted, now: 3000 * ms) }
        var data = client.receive()
        check(number(data, 32) == 8 && value(data, 80) == -1.5, "data again, not corrected yet")
        for seq in [12, 13] as [UInt32] {
            tilted.seq = seq
            queue.sync {
                reader.setFlat()
                reader.update(tilted, now: 3000 * ms)
            }
            data = client.receive()
            check(value(data, 76) == 0 && value(data, 80) == -1 && value(data, 84) == 0, "flat")
        }

        // The pad is unplugged.
        queue.sync { reader.update(nil, now: 3016 * ms) }
        check(value(client.receive(), 88) == 0, "still")
        _ = client.receive()
        _ = client.receive()
        client.send(listPorts)
        answers = (0..<4).map { _ in client.receive() }
        check(answers.allSatisfy { $0.count == 32 && $0[21] == 0 }, "no pad any more")

        // A port in use fails instead of being shared; closed, it is free.
        let other = DSUServer(queue: queue)
        check(queue.sync { openError(other, port) } == EADDRINUSE, "the port is in use")
        queue.sync { server.close() }
        queue.sync {}
        Thread.sleep(forTimeInterval: 0.05)
        check(queue.sync { openError(other, port) } == nil, "the port is free again")
        queue.sync { other.close() }

        print(failures == 0 ? "dsu_server     ok (\(checks) checks)" : "dsu_server     FAILED (\(failures) of \(checks) checks)")
        exit(failures == 0 ? 0 : 1)
    }

    nonisolated static func openError(_ server: DSUServer, _ port: UInt16) -> Int32? {
        do throws(DSUServer.Failure) { try server.open(port: port) } catch { return error.code }
        return nil
    }

    /// The driver's property: flat (accel y +1 g), gyro x 160 counts, a frame every 16 ms.
    nonisolated static func property(seq: UInt32, on: Bool) -> xpad_motion {
        var raw = [UInt8](repeating: 0, count: Int(XPAD_MOTION_RAW))
        raw[0] = 0xE0
        raw[13] = 160
        raw[22] = 0x20
        var blob = [UInt8](repeating: 0, count: 16 + raw.count)
        xpad_motion_put(&blob, on ? 1 : 0, seq, 1_000_000_000 + UInt64(seq) * 384_000, raw)
        var m = xpad_motion()
        _ = xpad_motion_get(blob, blob.count, &m)
        return m
    }

    static func number(_ p: [UInt8], _ offset: Int) -> UInt32 {
        guard p.count >= offset + 4 else { return 0 }
        return (0..<4).reduce(0) { $0 | UInt32(p[offset + $1]) << (8 * UInt32($1)) }
    }

    static func value(_ p: [UInt8], _ offset: Int) -> Float {
        p.count >= offset + 4 ? Float(bitPattern: number(p, offset)) : .nan
    }
}

/// A UDP client connected to 127.0.0.1:port.
final class Client {
    private let fd = socket(AF_INET, SOCK_DGRAM, 0)

    init(port: UInt16) {
        var address = sockaddr_in()
        let length = socklen_t(MemoryLayout<sockaddr_in>.size)
        address.sin_len = UInt8(length)
        address.sin_family = sa_family_t(AF_INET)
        address.sin_port = port.bigEndian
        address.sin_addr.s_addr = INADDR_LOOPBACK.bigEndian
        let result = withUnsafePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, length) }
        }
        DSUServerTest.check(result == 0, "connect")
    }

    func send(_ p: [UInt8]) {
        DSUServerTest.check(Darwin.send(fd, p, p.count, 0) == p.count, "send")
    }

    /// One packet; empty if none came in `wait` ms.
    func receive(wait: Int32 = 2000) -> [UInt8] {
        var p = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        guard poll(&p, 1, wait) == 1 else { return [] }
        var buffer = [UInt8](repeating: 0, count: 256)
        let count = recv(fd, &buffer, buffer.count, 0)
        return count > 0 ? Array(buffer[..<count]) : []
    }
}
