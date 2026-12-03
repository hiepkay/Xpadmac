//
//  MotionView.swift
//  XPadMac
//
//  The Motion section: the switch of the DSU server that gives the pad's
//  gyro and accelerometer to emulators, its status, and the live numbers,
//  as the emulator gets them, to check the axes with.
//
//  SPDX-License-Identifier: GPL-3.0-or-later
//

import SwiftUI

struct MotionView: View {
    @Bindable var output: MotionOutput

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                SectionHeader(
                    title: "Motion Sensors",
                    subtitle: "Sends the gyro and accelerometer of a GameSir G7 Pro (Xbox/GIP mode: cable 3537:1003, or 2.4 GHz dongle 3537:1004) to emulators over the DSU (cemuhook) protocol. Buttons and sticks still come from the Xbox Wireless Controller, as before.")

                if let message = output.message {
                    MessageBanner(message: message)
                }

                serverCard
                valuesCard
                steps
            }
            .padding(24)
        }
        .navigationTitle("Motion Sensors")
        // The numbers are read only while the section is on screen; the
        // server goes on without it.
        .onAppear { output.activate() }
        .onDisappear { output.deactivate() }
    }

    // MARK: Server

    private var serverCard: some View {
        Card(title: "DSU Server", systemImage: "antenna.radiowaves.left.and.right", tint: output.isServing ? .green : nil) {
            Toggle("Send motion to emulators (this Mac only, 127.0.0.1:\(String(DSU_PORT)))", isOn: $output.isEnabled)
                .toggleStyle(.switch)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 12, verticalSpacing: 6) {
                GridRow {
                    Text("Controller motion").foregroundStyle(.secondary)
                    Text(padStatus)
                }
                GridRow {
                    Text("Emulators").foregroundStyle(.secondary)
                    Text(clientStatus)
                }
                GridRow {
                    Text("Last error").foregroundStyle(.secondary)
                    Text(lastError)
                }
            }
        }
    }

    private var padStatus: String {
        if output.snapshot.isFlowing { return String(localized: "On, receiving data") }
        return output.snapshot.hasPad
            ? String(localized: "Off. Hold L3 + R3 for over 2 seconds, then let go. Through the dongle it can take up to 20 seconds; do not hold them again meanwhile. If it still does not turn on, unplug, plug in again, wait 10 seconds and retry.")
            : String(localized: "None yet. Connect the controller, wait 10 seconds, hold L3 + R3 for over 2 seconds and let go. Through the dongle it can take up to 20 seconds; do not hold them again meanwhile. If there is still none, update the driver in the Driver section, then unplug and plug in again.")
    }

    private var clientStatus: String {
        guard output.isServing else { return String(localized: "The server is off") }
        return output.snapshot.clients == 0 ? String(localized: "No program is connected") : String(localized: "Programs receiving: \(output.snapshot.clients)")
    }

    private var lastError: String {
        if let message = output.message { return message.detail ?? message.text }
        if let code = output.snapshot.sendError { return String(localized: "Could not send: \(String(cString: strerror(code)))") }
        return String(localized: "None")
    }

    // MARK: Live numbers

    private var valuesCard: some View {
        Card(title: "Live Values (as the emulator gets them)", systemImage: "gyroscope", tint: .accentColor) {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 18, verticalSpacing: 6) {
                GridRow {
                    Text("Gyro")
                    Text("°/s").gridColumnAlignment(.trailing)
                    Text("Angle turned").gridColumnAlignment(.trailing)
                    Text("Right direction")
                }
                .foregroundStyle(.secondary)
                gyroRow("Pitch", 0, String(localized: "nose up: positive"))
                gyroRow("Yaw", 1, String(localized: "turning right: positive (not measured on a real controller)"))
                gyroRow("Roll", 2, String(localized: "rolling right: positive"))
                Divider()
                GridRow {
                    Text("Accelerometer")
                    Text("g")
                    Text("")
                    Text("Expected")
                }
                .foregroundStyle(.secondary)
                accelRow("X", 0, String(localized: "right side down 90°: about +1"))
                accelRow("Y", 1, String(localized: "flat: about −1"))
                accelRow("Z", 2, String(localized: "nose up 90°: about +1"))
                GridRow {
                    Text("Magnitude")
                    number(magnitude, digits: 2)
                    Text("")
                    Text("still, in any pose: 0.85 to 1.15; outside that, the accelerometer is off").foregroundStyle(.secondary)
                }
            }
            HStack(spacing: 12) {
                Button("Reset Angles") { output.resetTurn() }
                    .help("Reset, turn the controller exactly 360° and read the angle: however far off it is, the gyro scale is off by as much")
                Button("Level Accelerometer") { output.setFlat() }
                    .disabled(!output.snapshot.isFlowing)
                    .help("Lay the controller flat and still on a table, then click: that pose becomes level, and is remembered")
                Text("Frames missed: \(output.snapshot.missed)").foregroundStyle(.secondary)
            }
        }
        .opacity(output.snapshot.isFlowing ? 1 : 0.5)
    }

    private var magnitude: Float {
        output.snapshot.values[..<3].reduce(0) { $0 + $1 * $1 }.squareRoot()
    }

    private func gyroRow(_ name: String, _ index: Int, _ expected: String) -> some View {
        GridRow {
            Text(name)
            number(output.snapshot.values[3 + index], digits: 1)
            number(output.snapshot.turn[index], digits: 0)
            Text(expected).foregroundStyle(.secondary)
        }
    }

    private func accelRow(_ name: String, _ index: Int, _ expected: String) -> some View {
        GridRow {
            Text(name)
            number(output.snapshot.values[index], digits: 2)
            Text("")
            Text(expected).foregroundStyle(.secondary)
        }
    }

    private func number(_ value: Float, digits: Int) -> some View {
        Text(String(format: "%+.\(digits)f", value))
            .font(.body.monospaced())
            .frame(minWidth: 70, alignment: .trailing)
    }

    // MARK: Guide

    private var steps: some View {
        Card(title: "Using It with Eden", systemImage: "list.number") {
            VStack(alignment: .leading, spacing: 8) {
                step(1, String(localized: "Connect the controller in Xbox mode (cable or dongle), wait about 10 seconds, then hold L3 + R3 for over 2 seconds and let go. Through the dongle it can take up to 20 seconds. Hold them again to turn it off; do that when you finish playing, the sensors do not turn themselves off."))
                step(2, String(localized: "The first time: lay the controller flat and still on a table and click \"Level Accelerometer\". Without that, tilt in the emulator may be wrong."))
                step(3, String(localized: "Turn on the switch above. Keep XPadMac open while you play (the window may be minimized)."))
                step(4, String(localized: "In Eden: press ⌘, (Settings or Preferences in Eden's menu) › Controls › Player 1, click \"Motion 1\", then shake the controller hard within 4 seconds, touching no button or stick."))
                step(5, String(localized: "If a direction is reversed, the \"Right direction\" column tells which axis it is."))
            }
        }
    }

    private func step(_ number: Int, _ text: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text("\(number).").monospacedDigit().foregroundStyle(.secondary)
            Text(text).fixedSize(horizontal: false, vertical: true)
        }
    }
}
