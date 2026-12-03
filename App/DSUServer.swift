//
//  DSUServer.swift
//  XPadMac
//
//  Gives the pad's motion to emulators (Eden, Dolphin, Cemu) over the DSU
//  ("cemuhook") protocol: a UDP socket on 127.0.0.1 only, one pad in slot 0,
//  one packet per motion frame to each client that asked for data in the
//  last 10 seconds. The packets themselves are Shared/dsu.c's. Everything
//  but init runs on the queue it is given.
//
//  SPDX-License-Identifier: GPL-3.0-or-later
//

import Darwin
import Dispatch

nonisolated final class DSUServer: @unchecked Sendable {
    struct Failure: Error {
        let code: Int32  // errno
    }

    private struct Client {
        var address: sockaddr_in
        var lastRequest: UInt64
        /// Packet number: per client, from 1 (Eden drops a repeated one).
        var packets: UInt32 = 0
    }

    private static let clientTimeout: UInt64 = 10_000_000_000
    private static let maxClients = 8

    /// The pad in slot 0, nil if there is none.
    var pad: xpad_motion?
    /// errno of the last packet that could not be sent.
    private(set) var sendError: Int32?
    /// The port in use (0: closed).
    private(set) var port: UInt16 = 0

    private let queue: DispatchQueue
    private let id = UInt32.random(in: 1...UInt32.max)
    private var fd: Int32 = -1
    private var source: DispatchSourceRead?
    private var clients: [Client] = []
    private var lastTime: UInt64 = 0
    private var isSending = false
    private var packet = [UInt8](repeating: 0, count: Int(DSU_MAX))

    init(queue: DispatchQueue) {
        self.queue = queue
    }

    /// Programs receiving the motion.
    var clientCount: Int {
        dropOldClients()
        return clients.count
    }

    /// Port 0 picks a free one (tests). No SO_REUSEADDR or SO_REUSEPORT: a
    /// second server on the port must fail, not share it.
    func open(port wanted: UInt16) throws(Failure) {
        guard fd < 0 else { return }
        let socket = Darwin.socket(AF_INET, SOCK_DGRAM, 0)
        guard socket >= 0 else { throw Failure(code: errno) }
        var address = sockaddr_in()
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        address.sin_len = UInt8(length)
        address.sin_family = sa_family_t(AF_INET)
        address.sin_port = wanted.bigEndian
        address.sin_addr.s_addr = INADDR_LOOPBACK.bigEndian
        let bound = withUnsafeMutablePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                fcntl(socket, F_SETFL, O_NONBLOCK) == 0 && bind(socket, $0, length) == 0 && getsockname(socket, $0, &length) == 0
            }
        }
        guard bound else {
            let code = errno
            Darwin.close(socket)
            throw Failure(code: code)
        }
        fd = socket
        port = UInt16(bigEndian: address.sin_port)
        sendError = nil
        let source = DispatchSource.makeReadSource(fileDescriptor: socket, queue: queue)
        source.setEventHandler { [weak self] in self?.receive() }
        source.setCancelHandler { Darwin.close(socket) }
        source.activate()
        self.source = source
    }

    func close() {
        guard let source else { return }
        end()
        source.cancel()
        self.source = nil
        fd = -1
        port = 0
        clients = []
    }

    /// One motion frame, and when it arrived (µs), to every client.
    func send(_ motion: xpad_motion, at time: UInt64) {
        guard fd >= 0 else { return }
        var motion = motion
        isSending = true
        dropOldClients()
        lastTime = max(time, lastTime + 1)  // Cemu ignores one that does not grow
        for i in clients.indices {
            clients[i].packets &+= 1
            let length = dsu_data(&packet, id, clients[i].packets, lastTime, &motion)
            transmit(length, to: clients[i].address)
        }
    }

    /// The motion stopped: "not turning" three times (UDP may lose one), then
    /// nothing. Eden would otherwise go on with the last rate it was given.
    func end() {
        guard isSending, var still = pad else { return }
        still.gyro = (0, 0, 0)
        for _ in 0..<3 { send(still, at: lastTime + 1000) }
        isSending = false
    }

    // MARK: Socket

    private func receive() {
        var buffer = [UInt8](repeating: 0, count: 128)
        for _ in 0..<64 {  // the source fires again if more is waiting
            var address = sockaddr_in()
            var length = socklen_t(MemoryLayout<sockaddr_in>.size)
            let count = withUnsafeMutablePointer(to: &address) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                    recvfrom(fd, &buffer, buffer.count, 0, $0, &length)
                }
            }
            guard count >= 0 else { return }
            answer(buffer, count, from: address)
        }
    }

    private func answer(_ request: [UInt8], _ count: Int, from address: sockaddr_in) {
        var parsed = dsu_request()
        switch Int(dsu_parse(request, count, &parsed)) {
        case DSU_VERSION:
            transmit(dsu_version(&packet, id), to: address)
        case DSU_INFO:
            withUnsafeBytes(of: &parsed.slot) { slots in
                for slot in slots.prefix(Int(parsed.slots)) {
                    if var pad {
                        transmit(dsu_info(&packet, id, slot, &pad), to: address)
                    } else {
                        transmit(dsu_info(&packet, id, slot, nil), to: address)
                    }
                }
            }
        case DSU_DATA:
            subscribe(address)
        default:
            break
        }
    }

    private func subscribe(_ address: sockaddr_in) {
        let now = DispatchTime.now().uptimeNanoseconds
        if let i = clients.firstIndex(where: {
            $0.address.sin_port == address.sin_port && $0.address.sin_addr.s_addr == address.sin_addr.s_addr
        }) {
            clients[i].lastRequest = now
            return
        }
        dropOldClients()
        if clients.count == Self.maxClients,
           let oldest = clients.indices.min(by: { clients[$0].lastRequest < clients[$1].lastRequest }) {
            clients.remove(at: oldest)
        }
        clients.append(Client(address: address, lastRequest: now))
    }

    private func dropOldClients() {
        let now = DispatchTime.now().uptimeNanoseconds
        clients.removeAll { now - $0.lastRequest > Self.clientTimeout }
    }

    private func transmit(_ length: Int32, to address: sockaddr_in) {
        var address = address
        let sent = withUnsafePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                sendto(fd, packet, Int(length), 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        if sent < 0 { sendError = errno }
    }
}
