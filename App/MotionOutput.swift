//
//  MotionOutput.swift
//  XPadMac
//
//  The motion section's model: the remembered switch of the DSU server, and
//  ten times a second, while the section is on screen, what the reader and
//  the server are doing.
//
//  SPDX-License-Identifier: GPL-3.0-or-later
//

import AppKit
import Dispatch
import Observation

/// What the section shows.
nonisolated struct MotionSnapshot: Equatable, Sendable {
    /// The driver has published motion for a pad since it was plugged in.
    var hasPad = false
    /// Its motion session is open and frames come.
    var isFlowing = false
    /// As sent to the emulator (the DSU axes): accel x y z (g), pitch yaw roll (deg/s).
    var values: [Float] = Array(repeating: 0, count: 6)
    /// Degrees about pitch, yaw and roll since the last reset.
    var turn: [Float] = Array(repeating: 0, count: 3)
    var missed = 0
    var clients = 0
    var sendError: Int32?
}

@MainActor
@Observable
final class MotionOutput {
    private static let enabledKey = "motionServerEnabled"
    /// The accelerometer's offset, x y z in g: one for all pads.
    private static let offsetKey = "motionAccelOffset"

    /// The DSU server's switch: off until the user turns it on, then remembered.
    var isEnabled = UserDefaults.standard.bool(forKey: enabledKey) {
        didSet {
            guard isEnabled != oldValue else { return }
            UserDefaults.standard.set(isEnabled, forKey: Self.enabledKey)
            apply()
        }
    }
    private(set) var isServing = false
    /// Why the server could not start.
    private(set) var message: StatusMessage?
    private(set) var snapshot = MotionSnapshot()

    /// The reader and the server live on this queue.
    @ObservationIgnored private let queue = DispatchQueue(label: "XPadMac.motion", qos: .userInteractive)
    @ObservationIgnored private let reader: MotionReader
    @ObservationIgnored private let server: DSUServer
    @ObservationIgnored private var isVisible = false
    @ObservationIgnored private var refreshTask: Task<Void, Never>?

    init() {
        let server = DSUServer(queue: queue)
        self.server = server
        reader = MotionReader(queue: queue, onPad: { server.pad = $0 }, onSample: { server.send($0, at: $1) },
                              onEnd: { server.end() })
        if let o = UserDefaults.standard.array(forKey: Self.offsetKey) as? [Float], o.count == 3 {
            reader.accelOffset = SIMD3(o[0], o[1], o[2])
        }
        // Quitting in the middle of a movement: tell the emulator it is over.
        NotificationCenter.default.addObserver(forName: NSApplication.willTerminateNotification, object: nil, queue: .main) { [queue, server] _ in
            queue.sync { server.close() }
        }
        apply()
    }

    /// The section appeared: the numbers are live even with the server off.
    func activate() {
        isVisible = true
        apply()
        refreshTask?.cancel()
        refreshTask = Task { [weak self] in
            while !Task.isCancelled {
                self?.refresh()
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
    }

    func deactivate() {
        isVisible = false
        refreshTask?.cancel()
        refreshTask = nil
        apply()
    }

    func resetTurn() {
        queue.sync { reader.resetTurn() }
    }

    /// The pad lies flat on the table now: remembers what its accelerometer is off by.
    func setFlat() {
        let o = queue.sync {
            reader.setFlat()
            return reader.accelOffset
        }
        UserDefaults.standard.set([o.x, o.y, o.z], forKey: Self.offsetKey)
    }

    private func apply() {
        let enabled = isEnabled, visible = isVisible
        let failure: DSUServer.Failure? = queue.sync {
            var failure: DSUServer.Failure?
            if enabled {
                do throws(DSUServer.Failure) { try server.open(port: UInt16(DSU_PORT)) } catch { failure = error }
            } else {
                server.close()
            }
            if enabled || visible { reader.start() } else { reader.stop() }
            return failure
        }
        isServing = enabled && failure == nil
        message = failure.map {
            StatusMessage(
                kind: .error,
                text: $0.code == EADDRINUSE
                    ? String(localized: "Port \(String(DSU_PORT)) is in use by another program. Quit it, then turn the switch off and on again.")
                    : String(localized: "Could not open port \(String(DSU_PORT))."),
                detail: String(cString: strerror($0.code)))
        }
    }

    private func refresh() {
        let latest = queue.sync {
            var s = MotionSnapshot()
            s.isFlowing = reader.isFlowing
            s.missed = reader.missed
            s.clients = server.clientCount
            s.sendError = server.sendError
            if var pad = reader.pad {
                s.hasPad = true
                dsu_axes(&pad, &s.values)
                // The angles through the same axis table.
                pad.gyro = (reader.turn.x, reader.turn.y, reader.turn.z)
                var mapped = s.values
                dsu_axes(&pad, &mapped)
                s.turn = Array(mapped[3...])
            }
            return s
        }
        if latest != snapshot { snapshot = latest }
    }
}
