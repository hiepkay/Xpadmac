//
//  DiagnosticsView.swift
//  XPadMac
//
//  The Diagnostics section: GameSir (0x3537) and Microsoft (0x045E) USB
//  devices from the IORegistry, the driver classes attached to each, and
//  the HID identity they end up publishing.
//

import SwiftUI

struct DiagnosticsView: View {
    let model: USBDiagnosticsModel

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                HStack(alignment: .top) {
                    SectionHeader(
                        title: "Chẩn đoán USB",
                        subtitle: "Thiết bị USB của GameSir (0x3537) và Microsoft (0x045E), cùng driver đang gắn vào từng thiết bị.")
                    Button {
                        model.refresh()
                    } label: {
                        Label("Làm mới", systemImage: "arrow.clockwise")
                    }
                    .controlSize(.large)
                    .disabled(model.isScanning)
                }

                scanInfo

                if model.devices.isEmpty {
                    ContentUnavailableView {
                        Label("Không có thiết bị phù hợp", systemImage: "cable.connector")
                    } description: {
                        Text("Không thấy thiết bị USB nào của GameSir hoặc Microsoft. Cắm tay cầm bằng cáp hoặc qua dock / bộ thu rồi bấm \"Làm mới\".")
                    }
                    .frame(maxWidth: .infinity, minHeight: 240)
                } else {
                    ForEach(model.devices) { device in
                        USBDeviceCard(device: device)
                    }
                }
            }
            .padding(24)
        }
        .navigationTitle("Chẩn đoán USB")
    }

    private var scanInfo: some View {
        HStack(spacing: 6) {
            if model.isScanning {
                ProgressView().controlSize(.small)
                Text("Đang quét IORegistry…")
            } else if let lastScan = model.lastScan {
                Text("Cập nhật lúc \(lastScan.formatted(date: .omitted, time: .standard)).")
            }
            if model.watchesHotplug {
                Text("Tự làm mới khi cắm / rút thiết bị USB.")
            }
        }
        .font(.callout)
        .foregroundStyle(.secondary)
    }
}

/// One USB device: identity, configuration, drivers, and the registry subtree.
private struct USBDeviceCard: View {
    let device: USBDeviceReport

    var body: some View {
        Card(title: device.productName, systemImage: "cable.connector", tint: verdictTint) {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 12, verticalSpacing: 6) {
                row("VID:PID", device.vidPid, monospaced: true)
                if let vendor = device.vendorName {
                    row("Nhà sản xuất", vendor)
                }
                if let location = device.locationID {
                    row("Vị trí (locationID)", String(format: "0x%08X", location), monospaced: true)
                }
                row("Cấu hình USB", device.configuration.map { "bConfigurationValue \($0)" } ?? "Chưa được cấu hình")
                row("Driver", driverSummary)
                if let hid = device.hidIdentity {
                    row("Thiết bị HID", hidSummary(hid), monospaced: false)
                }
                if let source = device.xpadSource {
                    row("XPadSource", source, monospaced: true)
                }
                if !device.clientProcesses.isEmpty {
                    row("Đang được mở bởi", device.clientProcesses.joined(separator: ", "))
                }
            }

            if let hint {
                Label(hint, systemImage: verdictSymbol)
                    .foregroundStyle(verdictTint)
                    .fixedSize(horizontal: false, vertical: true)
            }

            DisclosureGroup("Cây IORegistry (\(device.nodes.count) mục)") {
                VStack(alignment: .leading, spacing: 3) {
                    ForEach(device.nodes) { node in
                        RegistryNodeRow(node: node)
                    }
                }
                .padding(.top, 6)
                .textSelection(.enabled)
            }
        }
    }

    private func row(_ title: String, _ value: String, monospaced: Bool = false) -> some View {
        GridRow {
            Text(title).foregroundStyle(.secondary)
            Text(value)
                .font(monospaced ? .body.monospaced() : .body)
                .textSelection(.enabled)
        }
    }

    /// Driver classes in attach order, repeated ones collapsed ("… ×4").
    private var driverSummary: String {
        var order: [RegistryNode] = []
        var counts: [String: Int] = [:]
        for node in device.drivers {
            if counts[node.displayClass] == nil { order.append(node) }
            counts[node.displayClass, default: 0] += 1
        }
        guard !order.isEmpty else { return "Không có" }
        return order.map { node in
            let count = counts[node.displayClass] ?? 1
            let name = count > 1 ? "\(node.displayClass) ×\(count)" : node.displayClass
            switch node.origin {
            case .xpad: return "\(name) (XPadMac)"
            case .apple: return "\(name) (Apple)"
            case .thirdParty: return name
            }
        }
        .joined(separator: ", ")
    }

    private func hidSummary(_ hid: HIDIdentity) -> String {
        [hid.vidPid, hid.transport, hid.product].compactMap { $0 }.joined(separator: " · ")
    }

    private var verdictSymbol: String {
        switch device.verdict {
        case .xpad: "checkmark.circle.fill"
        case .apple: "info.circle.fill"
        case .thirdParty: "puzzlepiece.extension"
        case .none: "exclamationmark.triangle.fill"
        }
    }

    private var verdictTint: Color {
        switch device.verdict {
        case .xpad: .green
        case .apple: .blue
        case .thirdParty: .purple
        case .none: .orange
        }
    }

    /// What this device's state means for the user, when we can tell.
    private var hint: String? {
        let gameSir = device.vendorID == 0x3537
        let microsoft = device.vendorID == 0x045E
        let xpad = device.verdict == .xpad

        if xpad {
            return "Driver XPadMac đang điều khiển thiết bị này và trình bày nó với macOS như Xbox Wireless Controller."
        }
        if gameSir && device.productID == 0x1022 {
            return "Chế độ HID (Android): macOS nhận tay cầm nhưng GameController bỏ qua nó. Cài driver XPadMac để nó hiện ra như Xbox Wireless Controller."
        }
        if gameSir && device.productID == 0x100A {
            return "Chế độ Xbox 360 (XInput, giữ Xbox + Share khoảng 3 giây khi cắm cáp): macOS không có driver cho giao diện 0 (FF/5D/01). Cài driver XPadMac (XPad360Gamepad) rồi rút ra cắm lại để nó hiện ra như Xbox Wireless Controller."
        }
        if gameSir && device.verdict == .none {
            return device.configuration == nil
                ? "Chế độ GIP (Xbox): macOS không có driver cho tay cầm này nên nó chưa được cấu hình. Driver XPadMac sẽ nhận nó."
                : "Chế độ GIP (Xbox): thiết bị đã được cấu hình nhưng chưa có driver nào nhận."
        }
        if microsoft && Self.appleXboxPIDs.contains(device.productID) {
            return "macOS hỗ trợ sẵn tay cầm Xbox này; XPadMac không can thiệp."
        }
        if microsoft && Self.xpadXboxPIDs.contains(device.productID) {
            return "Tay cầm Xbox One đời đầu mà macOS không hỗ trợ sẵn; driver XPadMac sẽ nhận nó."
        }
        if device.verdict == .none {
            return "Chưa có driver nào nhận thiết bị này."
        }
        return nil
    }

    /// Microsoft PIDs Apple's XboxGamepad.dext drives.
    private static let appleXboxPIDs: Set<Int> = [0x028E, 0x02EA, 0x0B00, 0x0B12]
    /// Microsoft PIDs XPadMac's GIP personality matches (Xbox One 2013/2015, Elite 1).
    private static let xpadXboxPIDs: Set<Int> = [0x02D1, 0x02DD, 0x02E3]
}

/// One line of the registry subtree, indented by depth.
private struct RegistryNodeRow: View {
    let node: RegistryNode

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text(node.isUSBClient ? "\(node.className) — \(node.name)" : node.className)
                .font(.caption.monospaced())
            if let userClass = node.userClass {
                Text(userClass)
                    .font(.caption.monospaced().weight(.semibold))
                    .foregroundStyle(node.origin == .xpad ? Color.green : Color.accentColor)
            }
            if let interface = node.interface {
                Text(interface.label + (interface.isGIP ? " GIP" : interface.isXInput ? " XInput" : ""))
                    .font(.caption.monospaced())
                    .foregroundStyle(.secondary)
            }
            if let hid = node.hid {
                Text(hid.vidPid).font(.caption.monospaced()).foregroundStyle(.secondary)
            }
            if node.isDriver {
                Text("driver")
                    .font(.caption2.weight(.semibold))
                    .padding(.horizontal, 5)
                    .background(Color.secondary.opacity(0.15), in: Capsule())
            }
        }
        .padding(.leading, CGFloat(node.depth - 1) * 14)
    }
}
