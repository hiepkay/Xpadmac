//
//  MotionReader.swift
//  XPadMac
//
//  Reads the pad's motion from the XPadMotion registry property the driver
//  sets on its service (Shared/xpad_motion.h). macOS sends no notification
//  for it, so it is polled: every 4 ms while frames come (the pad sends one
//  every 16 ms), twice a second otherwise. One pad: with several it takes
//  the one IOKit returns first. Knows nothing of who gets the motion.
//  Everything but init runs on the queue it is given.
//
//  SPDX-License-Identifier: GPL-3.0-or-later
//

import Dispatch
import Foundation
import IOKit

nonisolated final class MotionReader: @unchecked Sendable {
    /// No new frame for this long: the motion has stopped, whatever the
    /// property says (an unplugged pad's service may go on giving its last value).
    private static let staleAfter: UInt64 = 250_000_000
    private static let fastPoll: DispatchTimeInterval = .milliseconds(4)
    private static let slowPoll: DispatchTimeInterval = .milliseconds(500)

    /// What the accelerometer reads beside gravity, in g: taken off every frame.
    var accelOffset = SIMD3<Float>()
    /// The pad's latest frame; nil while no service has the property.
    private(set) var pad: xpad_motion? {
        didSet { onPad(pad) }
    }
    /// New frames are coming.
    private(set) var isFlowing = false
    /// Frames the driver had and the polling did not see.
    private(set) var missed = 0
    /// Degrees turned about the pad's x, y and z since the last reset.
    private(set) var turn = SIMD3<Float>()

    private let queue: DispatchQueue
    /// What the property says, at every poll.
    private let onPad: @Sendable (xpad_motion?) -> Void
    /// A new frame and when it arrived, in µs (mach_absolute_time).
    private let onSample: @Sendable (xpad_motion, UInt64) -> Void
    /// The frames stopped.
    private let onEnd: @Sendable () -> Void

    private var timer: DispatchSourceTimer?
    private var activity: NSObjectProtocol?
    private var service: io_service_t = 0
    private var entryID: UInt64 = 0
    private var isFast = false
    private var lastSeq: UInt32?
    private var lastChange: UInt64 = 0
    private var lastTime: UInt64?

    init(queue: DispatchQueue, onPad: @escaping @Sendable (xpad_motion?) -> Void,
         onSample: @escaping @Sendable (xpad_motion, UInt64) -> Void, onEnd: @escaping @Sendable () -> Void) {
        self.queue = queue
        self.onPad = onPad
        self.onSample = onSample
        self.onEnd = onEnd
    }

    func start() {
        guard timer == nil else { return }
        let timer = DispatchSource.makeTimerSource(flags: .strict, queue: queue)
        timer.setEventHandler { [weak self] in self?.poll() }
        self.timer = timer
        setFast(false)
        timer.activate()
    }

    func stop() {
        guard let timer else { return }
        end()
        timer.cancel()
        self.timer = nil
        if let activity { ProcessInfo.processInfo.endActivity(activity) }
        activity = nil
        if service != 0 { IOObjectRelease(service) }
        service = 0
        pad = nil
        lastSeq = nil
    }

    func resetTurn() {
        turn = SIMD3<Float>()
    }

    /// The pad lies flat and still now: it feels 1 g on y and nothing else.
    func setFlat() {
        guard isFlowing, let a = pad?.accel else { return }
        accelOffset += SIMD3(a.0, a.1 - 1, a.2)
    }

    private func poll() {
        if !isFast { findService() }
        update(readProperty(), now: DispatchTime.now().uptimeNanoseconds)
    }

    /// What the property said at `now` (ns). Not private: the test drives it.
    func update(_ value: xpad_motion?, now: UInt64) {
        guard var m = value else {
            end()
            pad = nil
            return
        }
        m.accel = (m.accel.0 - accelOffset.x, m.accel.1 - accelOffset.y, m.accel.2 - accelOffset.z)
        pad = m
        guard m.on != 0 else {
            end()
            return
        }
        if m.seq != lastSeq {
            let previous = lastSeq
            lastSeq = m.seq
            lastChange = now
            if !isFast { setFast(true) }
            // The first value seen may be an old one: only a change is news.
            if let previous { received(m, after: previous) }
        } else if isFast, now - lastChange >= Self.staleAfter {
            end()
        }
    }

    private func received(_ m: xpad_motion, after previous: UInt32) {
        let time = UInt64(PollingClock.milliseconds(m.ticks) * 1000)
        if isFlowing {
            missed += Int(m.seq &- previous) - 1
            if let lastTime, time > lastTime {
                turn += SIMD3(m.gyro.0, m.gyro.1, m.gyro.2) * Float(time - lastTime) / 1_000_000
            }
        }
        isFlowing = true
        lastTime = time
        onSample(m, time)
    }

    private func end() {
        if isFast { setFast(false) }
        guard isFlowing else { return }
        isFlowing = false
        onEnd()
    }

    /// Sets the polling rate and keeps App Nap away from it: the emulator is
    /// in front, not this app.
    private func setFast(_ fast: Bool) {
        isFast = fast
        let interval = fast ? Self.fastPoll : Self.slowPoll
        timer?.schedule(deadline: .now() + interval, repeating: interval, leeway: fast ? .nanoseconds(0) : .milliseconds(50))
        if let activity { ProcessInfo.processInfo.endActivity(activity) }
        activity = ProcessInfo.processInfo.beginActivity(
            options: fast ? [.userInitiatedAllowingIdleSystemSleep, .latencyCritical] : .userInitiatedAllowingIdleSystemSleep,
            reason: "Reading the controller's motion")
    }

    /// The service that has the property now: after a replug it is another one.
    private func findService() {
        let match = IOServiceMatching("AppleUserHIDDevice") as NSMutableDictionary
        match["IOPropertyExistsMatch"] = XPAD_MOTION_KEY
        if service != 0 { IOObjectRelease(service) }
        service = IOServiceGetMatchingService(kIOMainPortDefault, match)
        var id: UInt64 = 0
        if service != 0 { IORegistryEntryGetRegistryEntryID(service, &id) }
        if id != entryID {
            entryID = id
            lastSeq = nil
        }
    }

    private func readProperty() -> xpad_motion? {
        guard service != 0,
              let data = IORegistryEntryCreateCFProperty(service, XPAD_MOTION_KEY as CFString, kCFAllocatorDefault, 0)?
                  .takeRetainedValue() as? Data else { return nil }
        var m = xpad_motion()
        return [UInt8](data).withUnsafeBufferPointer { xpad_motion_get($0.baseAddress, $0.count, &m) } != 0 ? m : nil
    }
}
